#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/ModelUpload.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/Standard/Programs.hpp>
#include <Renderer/StandardModel.hpp>
#include <Renderer/Vulkan/NativeTextures.hpp>
#include <Renderer/Vulkan/PipelineProbe.hpp>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <exception>
#include <iostream>
#include <thread>

namespace {
using namespace content_test;
using namespace cosmic;

NativeTextures::Image solid(unsigned color,bool wide,uint32_t width,uint32_t height) {
    return {width,height,true,[color,wide](std::span<uint8_t> pixels) {
        const size_t stride=wide ? 2 : 1;
        std::ranges::fill(pixels,uint8_t(0));
        for (size_t i=0;i<pixels.size();i+=4*stride) {
            for (size_t j=0;j<stride;++j) {
                pixels[i+color*stride+j]=255;
                pixels[i+3*stride+j]=255;
            }
        }
    },wide};
}

void simultaneousNativePages() {
    using Plan=vk::NativeTexturePlan;
    constexpr size_t bytes=Plan::pageTexels*4/8;
    NativeTextures source;
    std::atomic_uint calls{};
    for (unsigned i=0;i<8;++i)
        source.images.emplace_back().decode=IndependentDecode{[&,i](std::span<uint8_t> pixels,
                                                                     std::pmr::memory_resource&) {
            ++calls;
            std::ranges::fill(pixels,uint8_t(i));
        }};
    const auto upload=[&] {
        Plan::Pages pages;
        pages.texels=2*Plan::pageTexels;
        for (unsigned i=0;i<16;++i) pages.chains.push_back({i%8,bytes});
        for (uint32_t page=0;page<2;++page) {
            const auto part=pages.read(source,page);
            for (unsigned i=0;i<8;++i)
                check(std::ranges::all_of(part.subspan(i*bytes,bytes),[i](std::byte v){
                    return v==std::byte(i);
                }),"Concurrent native decodes mixed ordered image ranges");
        }
        check(!pages.decodedBytes(),"Concurrent native upload retained a decoded chain");
    };
    std::exception_ptr error;
    std::jthread other([&] {
        try { upload(); }
        catch (...) { error=std::current_exception(); }
    });
    upload();
    other.join();
    if (error) std::rethrow_exception(error);
    check(calls==32,"Concurrent native uploads replayed or lost independent images");
}

void nativePages() {
    using Plan=vk::NativeTexturePlan;
    simultaneousNativePages();
    // Exercise assembly independently of the mip calculator. Two full
    // pages precede an eight-byte split, then another direct page and
    // an exact or partially padded final page. GeometryUpload may read
    // every one of them repeatedly while splitting staging transfers.
    constexpr size_t bytes=Plan::pageTexels*4;
    for (size_t padding:{0u,4u}) {
        Plan::Pages pages;
        pages.texels=5*Plan::pageTexels-padding/4;
        pages.chains={{0,2*bytes+8},{1,3*bytes-8-padding}};
        NativeTextures source;
        source.images.resize(2);
        std::array<const std::byte*,2> decoded{};
        unsigned calls{};
        for (unsigned i=0;i<2;++i)
            source.images[i].decode=[&,i](std::span<uint8_t> pixels) {
                check(calls++==i,"Native upload repeated or reordered a page source");
                decoded[i]=std::as_bytes(pixels).data();
                std::ranges::fill(pixels,uint8_t(i+1));
            };
        for (uint32_t page=0;page<5;++page) {
            const auto part=pages.read(source,page);
            check(part.size()==bytes && pages.read(source,page).data()==part.data(),
                  "A split transfer lost its current native page");
            if (page<2 || page==3)
                check(part.data()==(page<2 ? decoded[0]+page*bytes : decoded[1]+bytes-8),
                      "A full native page was copied before staging");
            const auto first=page<2 ? bytes : page==2 ? size_t(8) : size_t(0);
            const auto tail=page==4 ? padding : 0;
            const auto uniform=[](std::span<const std::byte> data,std::byte value) {
                return std::ranges::all_of(data,[value](std::byte x){ return x==value; });
            };
            check(uniform(part.first(first),std::byte{1}) &&
                  uniform(part.subspan(first,bytes-first-tail),std::byte{2}) &&
                  uniform(part.last(tail),std::byte{0}),"Native page boundary or padding changed");
        }
        check(calls==2 && !pages.decodedBytes(),"A split native upload kept decoded source memory");
    }
    NativeTextures serial;
    // Both banks straddle pages, including odd mip sizes and the tail
    // of one chain sharing a page with the start of the next.
    serial.images={solid(0,true,17,7),solid(1,true,1025,513),
                   solid(1,false,37,9),solid(2,false,11,5),
                   solid(0,false,1025,865),solid(2,false,701,917)};
    for (uint32_t i=0;i<serial.images.size();++i) {
        auto& layer=serial.layers.emplace_back();
        layer.active=true;
        layer.images[0]=i+1;
    }
    const auto layers=uint32_t(serial.layers.size());
    const auto caller=std::this_thread::get_id();
    for (bool refuse:{false,true}) {
        auto grouped=serial;
        std::atomic_uint batches{}, retries{};
        for (size_t i=0;i<grouped.images.size();++i)
            grouped.images[i].decode=IndependentDecode{[&,i,fn=serial.images[i].decode](
                    std::span<uint8_t> pixels,std::pmr::memory_resource& scratch) {
                if (&scratch!=std::pmr::new_delete_resource()) {
                    ++batches;
                    if (refuse && i==0) {
                        // Force the shared budget to reject this group.
                        constexpr size_t excess=128u<<20;
                        auto* block=scratch.allocate(excess);
                        scratch.deallocate(block,excess);
                        throw std::runtime_error("Missing native decode scratch limit");
                    }
                } else if (i==0) ++retries;
                fn(pixels);
            }};
        unsigned custom{};
        for (unsigned i:{2u,3u}) grouped.images[i].decode=[&,i](std::span<uint8_t> pixels) {
            check(std::this_thread::get_id()==caller && i==2+custom++,"Native callback order changed");
            serial.images[i].decode(pixels);
        };
        const Plan baseline(serial,layers,128,128u<<20),plan(grouped,layers,128,128u<<20);
        for (unsigned bank:{0u,1u}) {
            auto& pages=*plan.planes[bank];
            check(pages.count()>1,"Expected a split native texture upload");
            for (uint32_t page=0;page<pages.count();++page) {
                const auto expected=baseline.planes[bank]->read(serial,page);
                for (int repeat=0;repeat<2;++repeat)
                    check(std::ranges::equal(expected,pages.read(grouped,page)),"Native texture page bytes changed");
            }
            check(!pages.decodedBytes() && !baseline.planes[bank]->decodedBytes(),
                  "A completed native texture bank retained its decoded image");
        }
        check(custom==2,"A custom callback was lost or replayed");
        if (std::thread::hardware_concurrency()>1)
            check(batches && retries==unsigned(refuse),"Independent decoders missed batching or serial retry");
    }
    auto broken=serial;
    std::atomic_uint calls{};
    struct DecodeError {};
    broken.images[0].decode=IndependentDecode{[&](std::span<uint8_t>,std::pmr::memory_resource&) {
        ++calls;
        throw DecodeError{};
    }};
    broken.images[1].decode=IndependentDecode{[&](std::span<uint8_t> dst,std::pmr::memory_resource&) {
        serial.images[1].decode(dst);
    }};
    const Plan failed(broken,layers,128,128u<<20);
    for (int i=0;i<2;++i) {
        try {
            failed.planes[0]->read(broken,0);
            throw std::runtime_error("A failed native decode returned partial data");
        } catch (const DecodeError&) {}
    }
    check(calls==1 && !failed.planes[0]->decodedBytes(),"A failed native upload replayed or retained a decoder");
}

// CPU-side upload policy. Deduplicating encoded source files must never
// collapse distinct edge, alpha-coverage or transfer-function semantics.
void sharedPlans() {
    for (bool clamp:{true,false}) {
        Fixture f;
        f.options.chartDensity=0;
        write(f.root/"Second.png",image(blue));
        auto doc=change(model(),R"("normalTexture":{"index":2})",R"("normalTexture":{"index":0})");
        doc=change(doc,R"("metallicRoughnessTexture":{"index":1})",R"("metallicRoughnessTexture":{"index":0})");
        doc=change(doc,R"("textures":[{"source":0},{"source":1},{"source":2}])",
            R"("samplers":[{"wrapS":33071,"wrapT":33648,"magFilter":9728}],
               "textures":[{"source":0},{"source":1},{"source":2},{"source":3,"sampler":0}])");
        if (!clamp) doc=change(doc,R"("source":3,"sampler":0)",R"("source":3)");
        doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Second.png\"}],\n \"buffers\":[");
        doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","emissiveFactor":[1,1,1],
            "emissiveTexture":{"index":0},"occlusionTexture":{"index":0},)");
        doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":3})");
        write(f.original,doc);
        const auto src=f.create();
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*src,f.pack,index);
        const auto packed=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,src->stats().payloadBytes);
        auto subset=stream.prepare(scene::Document::load(f.scene));
        auto verifyPlan=[&](const auto& assets) {
            const auto plan=cc::ModelUpload::texturePlan(assets.materials(),assets.textureSize(),{}).native;
            check(plan && plan->sourceBytes==blue.size() && plan->images.size()==(clamp ? 4u : 3u) &&
                  plan->layers.size()==2,"Upload counted bindings as encoded image sources");
            const auto& a=plan->layers[0].images;
            const auto& b=plan->layers[1].images;
            check(a[0]==1 && a[1]==2 && a[2]==2 && b[0]==3 && b[3]==(clamp ? 4u : 3u) && b[4]==2 &&
                  plan->images[0].srgb && !plan->images[1].srgb && plan->images[2].srgb &&
                  plan->images.back().srgb,"Incompatible native mip chains merged");
            for (const auto& map:plan->images) {
                check(map.decode.template target<IndependentDecode>()!=nullptr,
                      "Imported texture did not opt into independent decode");
                std::array<uint8_t,4> sample{};
                map.decode(sample);
                check(sample==std::array<uint8_t,4>{100,180,200,128},"Native upload altered source samples");
            }
        };
        verifyPlan(*src);
        verifyPlan(*packed);
        verifyPlan(*subset);
        write(f.source/"Second.png",image(red));
        auto edited=cc::Library::open(f.recipe,src);
        std::vector<TexturePatch> patches;
        check(cc::ModelUpload::compare(*src,*edited,patches)==cc::ModelUpload::Change::Layers &&
              patches.size()==1 && patches[0].native,"Lost a change to an independently editable image");
        const auto& edit=*patches.front().native;
        check(edit.rebuild==!clamp && edit.source->images.size()==4 &&
              edit.source->sourceBytes==blue.size()+red.size(),"Inconsistent image sharing after an edit");
        if (clamp) {
            check(edit.images.size()==1 && edit.images[0].index==2 &&
                  edit.images[0].pixels==std::vector<uint8_t>{212,70,100,255},
                  "The change modified an unrelated sampler view");
        }
        verifyPlan(*src);
        write(f.source/"Second.png",image(blue));
        const auto joined=cc::Library::open(f.recipe,edited);
        check(cc::ModelUpload::compare(*edited,*joined,patches)==cc::ModelUpload::Change::Layers &&
              patches.size()==1 && patches[0].native && patches[0].native->rebuild==!clamp,
              "Shared mip layout did not recover");
        verifyPlan(*joined);
    }
    std::cout << "Verified shared encoded images, independent mip chains and split/rejoin uploads\n";
}

struct TransmissionProbe final : vk::pipeline_jobs::Probe {
    std::atomic_uint builds{},dual{};
    void batch(size_t,unsigned,uint32_t,uint32_t,uint32_t,std::span<const uint8_t>) override {}
    void begin(size_t,std::string_view label,bool,uint64_t,uint64_t) override {
        if (label.starts_with("transmission")) ++builds;
        if (label=="transmissionDual") ++dual;
    }
    void end(size_t,bool) noexcept override {}
};

void transmissionFrames() {
    using Plan=vk::NativeTexturePlan;
    static_assert(Plan::unposedMaterial(4,5,0) && Plan::unposedMaterial(3,5,1) &&
                  !Plan::unposedMaterial(4,5,1) && !Plan::unposedMaterial(5,5,0) &&
                  !Plan::unposedMaterial(0,0,0) && !Plan::unposedMaterial(0,1,2));
    auto texture=std::make_shared<NativeTextures>();
    for (float rough : {.01f,.43f}) {
        auto& layer=texture->layers.emplace_back();
        layer.active=layer.alpha=true;
        layer.factors.color={.72f,.72f,.72f,.65f};
        layer.factors.finish={rough,0,0,0};
        layer.factors.film.transmission=.82f;
        layer.factors.film.coat=.25f;
        layer.factors.film.roughness=.1f;
    }
    const Plan plan(*texture,2,128,128u<<20);
    check(Plan::combineTransmission(plan.directory,0,false) && Plan::combineTransmission(plan.directory,1,false),
          "A neutral clearcoated layer requires only one blend factor");
    const auto reject=[&](auto changeRow) {
        auto rows=plan.directory;
        changeRow(rows);
        check(!Plan::combineTransmission(rows,0,false) && Plan::combineTransmission(rows,1,false),
              "A non-neutral layer or raw override reused a single color coefficient");
        check(Plan::combineTransmission(rows,0,true)==((rows[Plan::mediumRow].z&MaterialOptics::dispersionBit)==0) &&
              Plan::combineTransmission(rows,1,true),"A dual-source draw lost a tint or combined dispersive bands");
    };
    reject([](auto& r) { ++r[4].x; });
    reject([](auto& r) { r[0].x=1; });
    reject([](auto& r) { r[3].w|=32u; });
    for (uint32_t flag : {4u,8u,16u}) reject([&](auto& r) { r[3].z|=flag; });
    for (uint32_t bit : {MaterialOptics::dispersionBit,MaterialOptics::volumeBit,MaterialOptics::specularBit})
        reject([&](auto& r) { r[Plan::mediumRow].z|=bit; });

    // Two partly overlapping panes exercise both fixed-function blending
    // and the rough backdrop. Copying the fragment program forces the
    // ordinary three-channel path without changing its instructions.
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array meshes{standard::MeshSource{vertices,indices}};
    const std::array<uint8_t,4> white{255,255,255,255}, surface{128,128,0,0};
    const standard::TextureLayer layer{{1,white},{1,surface}};
    auto volume=texture->layers[0];
    volume.motion.active=true;
    auto& factors=volume.factors;
    factors.film.transmission=1.f;
    factors.film.ior=1.65f;
    factors.physical.mask=MaterialOptics::volumeBit|MaterialOptics::dispersionBit;
    factors.physical.surface={0,0,.8f,16};
    factors.physical.absorption={.3f,.6f,.9f,.55f};
    texture->layers.push_back(volume);
    // Both lobes read the same linear image. Its normal and roughness
    // channels vary independently across the pane, with a complete mip chain.
    texture->images.push_back({2,2,false,[](std::span<uint8_t> pixels) {
        constexpr std::array<uint8_t,20> data{
            72,80,230,255, 184,80,230,255, 72,176,230,255, 184,176,230,255, 128,128,255,255};
        std::ranges::copy(data,pixels.begin());
    }});
    auto& coated=texture->layers[1];
    for (auto map : {MaterialMap::Normal,MaterialMap::Surface,MaterialMap::CoatNormal,MaterialMap::CoatRoughness})
        coated.images[uint32_t(map)]=1;
    coated.factors.normalScale=.4f;
    coated.factors.film.normalScale=1.3f;
    coated.factors.film.coat=.8f;
    coated.factors.film.roughness=.9f;
    const std::array layers{layer,layer,layer};
    const std::array table{standard::transmission(0,0,true),standard::transmission(1,0,true),
                           standard::unlit(0,{1,1,1}),standard::unlit(0,{0,0,0}),
                           standard::transmission(2,0,true)};
    const standard::Model model(meshes,layers,table,0,{},standard::TexturePlan{0,{},texture});
    const auto geometry=model.geometry();
    auto world=model.createScene();
    world->add(0,glm::mat4(1),std::array{0u});
    glm::mat4 moved(1);
    moved[3]={1,0,.2f,1};
    world->add(0,moved,std::array{1u});
    auto capture=[&](bool custom) {
        TransmissionProbe probe;
        vk::pipeline_jobs::Observe observe(probe);
        auto programs=standard::shaders(geometry);
        std::vector<uint32_t> copy;
        if (custom) {
            copy.assign(programs.fragment.begin(),programs.fragment.end());
            programs.fragment=copy;
        }
        check(standard::detail::dualTransmissionShader(programs).empty()==custom,"Unexpected overlay specialization");
        RendererOptions options;
        options.rays=RayMode::Off;
        options.gi=GlobalIllumination::Environment;
        options.path=RenderPath::Visibility;
        options.validate=true;
        options.ambient=AmbientMode::Off;
        options.antialiasing=AntiAliasing::Off;
        options.optics=false;
        Renderer renderer(OffscreenTarget{96,64},geometry,programs,options);
        View view{{.5f,0,3},{.5f,0,0},1.f,0};
        view.cut=view.resetTransport=true;
        auto draw=[&](RenderScene& scene) {
            const auto pixels=renderer.renderMappedDisplay(view,scene);
            return std::vector<uint32_t>(pixels.begin(),pixels.end());
        };
        auto neutral=draw(*world);
        if (!custom) {
            const auto replace=[&](std::shared_ptr<const NativeTextures> source) {
                auto edit=std::make_shared<NativeTextureEdit>();
                edit->source=std::move(source);
                edit->rebuild=true;
                renderer.replaceTextureLayers(world->geometryKey(),std::array{TexturePatch{1,{},{},edit}});
                return draw(*world);
            };
            const auto independent=[](const NativeTextures& input) {
                auto split=std::make_shared<NativeTextures>(input);
                split->images.push_back(input.images[0]);
                for (auto map : {MaterialMap::CoatNormal,MaterialMap::CoatRoughness})
                    split->layers[1].images[uint32_t(map)]=2;
                return split;
            };
            check(replace(independent(*texture))==neutral,"Shared coat maps changed the two lobes");
            auto alternate=std::make_shared<NativeTextures>(*texture);
            auto& film=alternate->layers[1].factors.film;
            using Edge=TextureSampler::Edge;
            film.normalMap=film.roughnessMap=TextureSampler(Edge::Repeat,Edge::Repeat,true,TextureSampler::Min::Nearest);
            auto nearest=replace(alternate);
            check(nearest!=neutral && replace(independent(*alternate))==nearest,
                  "Shared coat maps ignored distinct filtering");
            check(replace(texture)==neutral,"Rebinding shared coat maps changed the original frame");
        }
        auto tint=std::make_shared<NativeTextures>(*texture);
        tint->layers[0].factors.color[0]=.05f;
        auto patch=std::make_shared<NativeTextureEdit>();
        patch->source=tint;
        renderer.replaceTextureLayers(world->geometryKey(),std::array{TexturePatch{0,{},{},patch}});
        auto colored=draw(*world);
        check(neutral!=colored,"Changing transmission tint had no visible effect");
        // A uniform sky gives identical radiance at every refracted tap.
        // Resolve red and blue displacements against sharp opaque edges.
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=0;
        view.lighting.emissionScale=1;
        const auto stripes=[](RenderScene& scene) {
            for (uint32_t i=0;i<24;++i) {
                glm::mat4 stripe(1);
                stripe[0].x=.125f;
                stripe[1].y=2.f;
                stripe[3]={.5f+(float(i)-11.5f)*.25f,0,-1.5f,1};
                scene.add(0,stripe,std::array{2u+i%2});
            }
        };
        auto dispersed=model.createScene();
        stripes(*dispersed);
        auto backdrop=draw(*dispersed);
        check(std::any_of(backdrop.begin()+32*96+48,backdrop.begin()+32*96+64,
                          [&](uint32_t pixel) { return pixel!=backdrop[32*96+48]; }),
              "The refraction target lacks contrast");
        dispersed->add(0,moved,std::array{4u});
        auto prism=draw(*dispersed);
        check(prism!=backdrop,"The prism did not cover the refraction target");
        MaterialPose pose{};
        pose.factors[0]=std::bit_cast<glm::vec4>(factors.color);
        pose.factors[1]=std::bit_cast<glm::vec4>(factors.finish);
        pose.factors[2]={factors.normalScale,factors.visibility,factors.film.coat,factors.film.roughness};
        pose.factors[3]={factors.film.normalScale,factors.film.transmission,factors.film.ior,0};
        for (size_t i=0;i<opticalFactors.size();++i)
            pose.factors[4+i]=std::bit_cast<glm::vec4>(factors.physical.*opticalFactors[i]);
        auto animated=model.createScene({}, {pose});
        stripes(*animated);
        animated->add(0,moved,std::array{4u});
        check(draw(*animated)==prism,"An identical animated material changed the dispersive output");
        pose.factors[9].w=0;
        check(animated->sampleMaterials({&pose,1}),"The animated dispersion key was ignored");
        auto clear=draw(*animated);
        check(clear!=prism,"The probe did not resolve wavelength-dependent refraction");
        pose.factors[9].w=factors.physical.surface[3];
        check(animated->sampleMaterials({&pose,1}) && draw(*animated)==prism,
              "Restoring animated dispersion did not reproduce the original refraction");
        // The rough pane stays static while the overlapping prism changes
        // dispersion. Its pose is indexed by material 4, not source layer 2.
        animated->add(0,glm::mat4(1),std::array{1u});
        for (const auto& packet:animated->draws()) if (packet.transmission)
            check(Plan::unposedMaterial(packet.materialIndex,animated->materials().size(),
                                       animated->materialPoses().size())==(packet.materialIndex==1),
                  "An unrelated material pose changed the transmission draw selection");
        auto mixed=draw(*animated);
        pose.factors[9].w=0;
        check(mixed!=prism && animated->sampleMaterials({&pose,1}),"Missing static pane or animated prism");
        auto mixedClear=draw(*animated);
        pose.factors[9].w=factors.physical.surface[3];
        check(mixedClear!=mixed && animated->sampleMaterials({&pose,1}) && draw(*animated)==mixed,
              "Changing and restoring a posed prism altered the mixed transmission frame");
        check((probe.builds==1 || probe.builds==3) && (!probe.dual || (!custom && probe.builds==1)),
              "Changing glass properties created an extra pipeline or changed custom shader dispatch");
        if (!custom) std::cout << "Dual-source transmission pipelines " << probe.dual.load() << '\n';
        return std::array{std::move(neutral),std::move(colored),std::move(prism),std::move(clear),
                          std::move(mixed),std::move(mixedClear)};
    };
    check(capture(false)==capture(true),"Transmission differed from the three-channel reference");
}

void verify() {
    Fixture f;
    f.options.chartDensity=0;
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    const auto start=doc.find(R"("materials":[)");
    const auto end=doc.find(R"("textures":[)",start);
    doc.replace(start,end-start,R"("materials":[
        {"name":"Tile","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
        {"name":"Gold","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
        )");
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    Application host({.mode=WindowMode::Offscreen});
    transmissionFrames();
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    auto geometry=assets.geometry();
    assets.publish();
    check(geometry.nativeTextures && geometry.nativeTextures->images.size()==2 &&
          geometry.nativeTextures->layers[0].images[0]==1 && geometry.nativeTextures->layers[1].images[0]==2,
          "The test requires two distinct native color layers");
    // Make the second image begin in the middle of the first row and
    // span several pages. The neighboring images must survive every edit.
    auto source=std::make_shared<NativeTextures>(*geometry.nativeTextures);
    source->images[0]=solid(0,true,17,7);
    source->images[1]=solid(2,true,2049,1025);
    source->images.push_back(solid(1,false,3,3));
    geometry.nativeTextures=source;
    RendererOptions options;
    options.rays=RayMode::Off;
    options.path=RenderPath::Visibility;
    // Inspect the material, independent of display color grading.
    options.debug=DebugView::Base;
    options.validate=true;
    options.ambient=AmbientMode::Off;
    options.antialiasing=AntiAliasing::Off;
    options.optics=false;
    Renderer renderer(OffscreenTarget{256,256},geometry,standard::shaders(geometry),options);
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.orthographicHeight=2.5f;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=10;
    view.cut=view.resetTransport=true;
    auto capture=[&] {
        auto pixels=renderer.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(pixels.begin(),pixels.end());
    };
    auto verifyColors=[&](unsigned first,unsigned second) {
        auto pixels=capture();
        check(pixels.size()==256*256,"Invalid native texture frame");
        for (unsigned y=30;y<=225;y+=3) for (unsigned x=30;x<=225;x+=3) {
            if (x+y>=252 && x+y<=260) continue;
            const auto v=pixels[256*y+x];
            const unsigned channel=x+y>256 ? first : second;
            const auto rgb=v&0xffffffu;
            const auto shift=16u-8u*channel;
            if (((rgb>>shift)&255u)<=64 || (rgb&~(255u<<shift))!=0) {
                std::cerr << "Native pixel " << x << "," << y << " expected channel " << channel
                          << " got 0x" << std::hex << rgb << " next to 0x" << (pixels[192*256+192]&0xffffffu) << std::dec << '\n';
                throw std::runtime_error("A native update or its neighbor lost the expected color");
            }
        }
        return pixels;
    };
    const auto original=verifyColors(0,2);
    const auto& key=assets.target().geometryKey();
    auto apply=[&](uint32_t slot,std::shared_ptr<const NativeTextureEdit> edit) {
        renderer.replaceTextureLayers(key,std::array{TexturePatch{slot,{},{},std::move(edit)}});
    };
    auto patch=[&](const std::shared_ptr<NativeTextures>& next,uint32_t index) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=next;
        const auto& image=next->images.at(index);
        auto& copy=edit->images.emplace_back();
        copy.index=index;
        copy.pixels.resize(size_t(image.mipBytes()));
        image.decode(copy.pixels);
        return edit;
    };
    auto rebuild=[&](const std::shared_ptr<NativeTextures>& next) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=next;
        edit->rebuild=true;
        apply(1,edit);
    };
    // The visibility depth pass can use only the directory when a binding
    // rules out cutouts. Replacing the shadow shader with a private copy
    // forces the sampled reference without changing the rendered image.
    auto depth=[&](bool customShadow,bool cutouts,bool customResolve=false) {
        std::atomic_uint decodes{};
        auto inputs=std::make_shared<NativeTextures>(*source);
        for (auto& image:inputs->images) {
            image.decode=[&decodes,read=image.decode](std::span<uint8_t> pixels) {
                ++decodes;
                read(pixels);
            };
        }
        auto binding=geometry;
        binding.alphaTests=cutouts;
        binding.nativeTextures=inputs;
        auto programs=standard::shaders(binding);
        auto shadow=programs.cutoutShadowFragment;
        std::vector<uint32_t> borrowed(shadow.begin(),shadow.end());
        if (customShadow) programs.cutoutShadowFragment=borrowed;
        const auto resolve=programs.deferred.resolve;
        std::vector<uint32_t> privateResolve(resolve.begin(),resolve.end());
        if (customResolve) programs.deferred.resolve=privateResolve;
        auto settings=options;
        settings.debug=DebugView::Depth;
        Renderer diagnostic(OffscreenTarget{256,256},binding,programs,settings);
        auto draw=[&] {
            auto image=diagnostic.renderMappedDisplay(view,assets.target());
            return std::vector<uint32_t>(image.begin(),image.end());
        };
        const auto initial=draw();
        const bool sampled=customShadow || cutouts || customResolve;
        check(initial.size()==256*256 && (sampled ? decodes>0 : decodes==0),
              "Incorrect native image dependencies for depth drawing");
        if (!sampled) {
            auto edit=patch(source,1);
            edit->source=inputs;
            auto update=[&] { diagnostic.replaceTextureLayers(key,std::array{TexturePatch{1,{},{},edit}}); };
            const auto last=edit->images[0].pixels.back();
            edit->images[0].pixels.pop_back();
            reject(update);
            edit->images[0].pixels.push_back(last);
            update();
            check(draw()==initial,"Native pixel patch changed opaque depth");
            edit->rebuild=true;
            edit->images.clear();
            update();
            check(draw()==initial && decodes==0,"Depth directory rebuild sampled an unused texture");
        }
        return initial;
    };
    const auto opaqueDepth=depth(false,false);
    check(opaqueDepth==depth(true,false) && opaqueDepth==depth(false,true) && opaqueDepth==depth(false,false,true),
          "Depth changed with an equivalent shadow, resolve or coverage profile");
    reject([&] { apply(1,patch(source,2)); });
    auto invalid=patch(source,1);
    invalid->images[0].pixels.pop_back();
    reject([&] { apply(1,invalid); });
    auto duplicate=patch(source,1);
    duplicate->images.push_back(duplicate->images[0]);
    reject([&] { apply(1,duplicate); });
    auto changed=std::make_shared<NativeTextures>(*source);
    changed->images[1].srgb=false;
    reject([&] { rebuild(changed); });
    changed->images[1]=solid(0,false,3,7);
    reject([&] { apply(1,patch(changed,1)); });
    check(capture()==original,"An invalid texture patch changed a frame");
    // This pipeline supports both encodings. A full rebuild must
    // relocate the changed image to and from the sRGB array.
    rebuild(changed);
    verifyColors(0,0);
    rebuild(source);
    check(capture()==original,"The precision round trip changed neighboring texels");
    std::vector<uint8_t> green(16*16*4);
    solid(1,false,16,16).decode(green);
    renderer.replaceTextureLayers(key,std::array{TexturePatch{0,green,{}}});
    const auto mixed=verifyColors(1,2);
    changed->images[1]=solid(0,true,2049,1025);
    apply(1,patch(changed,1));
    auto redFrame=verifyColors(1,0);
    // A native factor change alone must reach the GPU as well.
    auto dimmer=std::make_shared<NativeTextures>(*changed);
    dimmer->layers[1].factors.color[0]=.08f;
    apply(1,std::make_shared<NativeTextureEdit>(NativeTextureEdit{dimmer}));
    auto darker=capture();
    check(darker[64*256+64]!=redFrame[64*256+64] && darker[192*256+192]==redFrame[192*256+192],
          "A native factor change altered the wrong material");
    apply(1,std::make_shared<NativeTextureEdit>(NativeTextureEdit{changed}));
    check(capture()==redFrame,"Restoring the original factor changed the image");
    auto resized=std::make_shared<NativeTextures>(*changed);
    resized->images[1]=solid(2,true,2053,9);
    auto broken=std::make_shared<NativeTextures>(*resized);
    broken->images[1].decode=[](std::span<uint8_t>) { throw std::runtime_error("Injected image decoding failure"); };
    reject([&] { rebuild(broken); });
    check(capture()==redFrame,"Failed private page preparation changed the visible library");
    rebuild(resized);
    check(verifyColors(1,2)==mixed,"A resized image invalidated a neighboring override");
    rebuild(source);
    check(verifyColors(1,2)==mixed,"Returning to the first image displaced a resident edit");
    apply(0,patch(source,0));
    check(verifyColors(0,2)==original,"A native update failed to reclaim its own overridden layer");
    // A program address hides the encoding of its primary image and
    // every additional operand. Exercise actual page replacement on
    // an eight-bit renderer with a short, interpolated UV palette.
    auto narrow=std::make_shared<NativeTextures>(*source);
    narrow->images={solid(0,false,3,7),solid(2,false,4,4),solid(2,false,1,1),
                    solid(0,false,2,2),solid(1,false,3,4),solid(2,false,2,1)};
    narrow->images[3].srgb=narrow->images[4].srgb=false;
    auto& layer=narrow->layers[1];
    using Step=TextureStep;
    layer.factors.physical.mask=MaterialOptics::anisotropyBit;
    layer.expressions.refraction.mode=RefractionInputs::tinted;
    layer.expressions.steps={{0,Step::primary},{0,Step::sample},{0,Step::firstBlend},
        {Step::rotation,Step::sample},{Step::ior,Step::sample},{Step::filter,Step::sample}};
    layer.expressionImages={3,4,5,6};
    auto shortPalette=geometry;
    shortPalette.nativeTextures=narrow;
    std::array ranges{VertexUVRange{0,uint32_t(geometry.vertices.size()),1}};
    std::vector<glm::vec2> coordinates(geometry.vertices.size(),glm::vec2(.25f,.75f));
    shortPalette.uvRanges=ranges;
    shortPalette.additionalUV=coordinates;
    const auto shaders=standard::shaders(shortPalette);
    check(!shaders.pullRasterUVs,"The test requires indexed UVs");
    Renderer indexed(OffscreenTarget{256,256},shortPalette,shaders,options);
    auto replace=[&](std::shared_ptr<const NativeTextures> next) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=std::move(next);
        edit->rebuild=true;
        indexed.replaceTextureLayers(key,std::array{TexturePatch{1,{},{},edit}});
    };
    const auto indexedFrame=[&] {
        auto image=indexed.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(image.begin(),image.end());
    };
    check(indexedFrame()==original,"A layered swatch changed the original colors");
    for (size_t i=1;i<narrow->images.size();++i) {
        auto wide=std::make_shared<NativeTextures>(*narrow);
        wide->images[i]=solid(1,true,2,2);
        wide->images[i].srgb=narrow->images[i].srgb;
        reject([&] { replace(wide); });
    }
    auto leaf=std::make_shared<NativeTextures>(*narrow);
    leaf->layers[1].expressions.steps[1].bindVertexStream(2);
    reject([&] { replace(leaf); });
    check(indexedFrame()==original,"An incompatible shader edit changed the frame");
    leaf->layers[1].expressions.steps[1].bindVertexStream(1);
    replace(leaf);
    check(indexedFrame()==original,"The indexed path failed to read the secondary UV");
    std::cout << "Verified shared pages, RGBA16 updates, layered edits, private resize, rollback and overrides\n";
}
} // namespace

int main(int,char**) {
    try {
        nativePages();
        sharedPlans();
        verify();
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during native texture changes");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
