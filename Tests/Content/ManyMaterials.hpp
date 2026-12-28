#pragma once

#include "../ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/ModelUpload.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/TextureQueue.hpp>
#include <Renderer/Vulkan/NativeTextures.hpp>
#include <Renderer/Vulkan/WorkingLayers.hpp>
#include <Assets/TextureMips.hpp>
#include <bit>
#include <limits>

namespace content_test {

// Distinct cutoffs and emission factors need independent source IDs even
// when every diffuse, roughness and normal input is a constant. Mix in
// older packed swatches that differ by just one authored channel.
inline void constantMaterialPool() {
    using namespace cosmic;
    const vk::WorkingLayers identity(2,2,nullptr,false);
    for (const auto value:{-2.25f,0.875f,std::numeric_limits<float>::quiet_NaN()})
        check(std::bit_cast<uint32_t>(identity.shaderLayer(value))==std::bit_cast<uint32_t>(value),
              "An untextured custom shader parameter was converted to a texture index");
    constexpr uint32_t count=2055, side=4, raw=4, firstRaw=count-raw;
    constexpr uint32_t bytes=side*side*4;
    std::vector<cc::Material> materials(count);
    for (uint32_t i=0;i<count;++i) {
        auto p=std::make_shared<cc::Pixels>();
        p->cutoff=float(i+1)/(count+1);
        p->emission={0.f,float(i),1.f};
        const bool specular=i%2==0;
        p->color.assign(bytes,255);
        if (specular) p->reflectance.assign(bytes,255);
        p->surface.assign(bytes,specular ? 0 : 255);
        for (size_t j=0;j<bytes;j+=4) p->surface[j]=p->surface[j+1]=128;
        if (i==firstRaw) p->color.back()=254;
        if (i==firstRaw+1) p->reflectance[0]=0;
        if (i==firstRaw+2) p->lighting.assign(bytes,0);
        if (i==firstRaw+3) p->surface[1]=127;
        materials[i].storage={i,i};
        materials[i].data=std::move(p);
    }
    const auto pair=2*mips::chainBytes(side);
    const cc::TexturePolicy policy{raw*pair,side*4,2};
    const auto plan=cc::ModelUpload::texturePlan(materials,side,policy);
    check(plan.native && plan.source && plan.source->compactNative && plan.native->images.empty(),
          "Constant sources consumed texture pages or duplicate streaming pins");
    std::vector<standard::TextureLayer> layers;
    std::vector<SceneMaterial> table;
    cc::ModelUpload::appendMaterials(materials,side,layers,table);
    for (uint32_t i=0;i<count;++i) {
        const auto& layer=plan.native->layers.at(i);
        check(layer.active==(i<firstRaw) && (!layer.active || (layer.alpha && layer.specular==(i%2==0))),
              "Constant source lost coverage, workflow or a nonuniform legacy sample");
        check((i==firstRaw+2)==!layers[i].lighting.rgba.empty() &&
              (i>=firstRaw && i%2==0)==!layers[i].reflectance.rgba.empty(),
              "Constant or legacy source has the wrong auxiliary storage");
    }
    for (const auto limit:{2048u,count}) {
        const vk::WorkingLayers layout(count,limit,plan.native.get(),true,plan.source->compactNative);
        check(layout.uploadCount()==raw && layout.slot(firstRaw)==0 && layout.slot(count-1)==raw-1,
              "Streaming map changed the raw working slots");
        streaming::TextureQueue queue(*plan.source,count,plan.residentSide,plan.residentSide,layout.mapping(),limit);
        queue.validate(table,{});
        const auto stats=queue.stats();
        check(stats.pinned==raw && stats.detailBytes==policy.detailBytes && stats.layers==count &&
              stats.fallbackBytes==2*raw*mips::chainBytes(plan.residentSide),
              "Physical residency was charged against the wrong source set");
    }
    bool refused=false;
    try { (void)cc::ModelUpload::texturePlan(materials,side,{(raw-1)*pair,side*4,2}); }
    catch (const std::length_error&) { refused=true; }
    check(refused,"An explicit streaming budget discarded legacy cutout coverage");

    // With no coverage pins and plenty of room for replacements, a
    // mixed library must still rank the four raw sources independently
    // of the permanently resident native constants.
    for (auto& material:materials) {
        auto p=std::make_shared<cc::Pixels>(*material.data);
        p->cutoff=0;
        material.data=std::move(p);
    }
    const auto mixed=cc::ModelUpload::texturePlan(materials,side,{3*pair,side*4,2});
    check(mixed.native && mixed.source && mixed.source->compactNative && mixed.source->pinned.empty(),
          "A relaxed budget duplicated native constants");
    const vk::WorkingLayers layout(count,count,mixed.native.get(),true,mixed.source->compactNative);
    streaming::TextureQueue queue(*mixed.source,count,mixed.residentSide,mixed.residentSide,layout.mapping(),count);
    queue.request(0,100);
    queue.request(firstRaw,1);
    queue.request(count-1,2);
    queue.select();
    check(queue.nativeCount()==firstRaw && queue.stats().capacity==2 && queue.stats().wanted==2 &&
          queue.stats().missing==2 && queue.resident(0) && !queue.resident(firstRaw),
          "A native hint displaced a raw working source");
    // A voxel draw needs its permanent physical slice even if the
    // camera promotes a different material into the same detail slot.
    check(layout.shaderLayer(0)==0 && layout.shaderLayer(float(firstRaw-1))==0 &&
          layout.shaderLayer(0,queue.mapping())==0,
          "A native voxel draw addressed a missing working layer");
    for (uint32_t i=firstRaw;i<count;++i) {
        const auto slice=i-firstRaw;
        check(layout.shaderLayer(float(i))==float(slice) && layout.owner(slice)==i &&
              layout.shaderLayer(float(i),queue.mapping())==-float(slice+1u),
              "Voxel color did not follow its compacted legacy source");
    }
}

// The mesh has only two visible triangles. Its named variants require
// more independent native sources than one physical image can hold.
// The opt-in CPU stress run checks the entire address space through
// source, recipe, pack, stream index and device directory generation.
inline void manyMaterials(bool fullDirectory=false) {
    using namespace cosmic;
    constantMaterialPool();
    {
        auto source=std::make_shared<NativeTextures>();
        auto& layer=source->layers.emplace_back();
        layer.active=true;
        auto& optics=layer.factors.physical;
        using O=MaterialOptics;
        constexpr uint32_t flags=O::specularBit|O::sheenBit|O::anisotropyBit|O::iridescenceBit;
        optics.mask=flags;
        optics.sheen[3]=.75f;
        optics.surface[1]=1.57f;
        optics.iridescence={1.3f,0,0,1};
        Geometry geometry{};
        geometry.nativeTextures=source;
        check(optics.valid() && optics.shaderLayers(false)==O::specularBit && !geometry.usesOpticalLayers(),
              "Inert optical factors required additional render targets");
        vk::NativeTexturePlan directory(*source,1,128,1024*1024);
        check(directory.directory[vk::NativeTexturePlan::mediumRow].z==flags,
              "Pipeline selection removed authored optical parameters");
        layer.motion.active=true;
        check(optics.shaderLayers(true)==flags && geometry.usesOpticalLayers(),
              "Rest values masked animated optical layers");
        layer.motion.active=false;
        optics.iridescence[1]=100;
        check(optics.valid() && optics.shaderLayers(false)==(O::specularBit|O::iridescenceBit) &&
              geometry.usesOpticalLayers(),"A reversed thickness interval lost its iridescence");
        optics.surface[0]=1e-10f;
        optics.sheen[2]=1e-10f;
        check(optics.shaderLayers(false)==flags,"A nonzero optical factor was rounded away");
        optics.iridescence[3]=0;
        check(optics.shaderLayers(false)==(flags&~O::iridescenceBit),"Zero-strength iridescence remained active");
    }
    TextureExpressions programs;
    programs.refraction.mode=RefractionInputs::tinted;
    programs.refraction.filter={1,.8f,.25f};
    check(programs.valid() && programs.extended() && !vk::programFeatures(programs),
          "A constant refractive tint enabled the image program interpreter");
    programs.steps={{0,TextureStep::primary},{0,TextureStep::isolated|TextureStep::firstBlend}};
    check(programs.valid() && vk::programFeatures(programs)==(1u<<16),
          "A map enabled unrelated index, filter or rotation code");
    for (uint32_t lane=1;lane<=3;++lane) {
        programs.steps.push_back({TextureStep::rotation+lane-1,TextureStep::sample});
        check(programs.valid() && vk::programFeatures(programs)==(((2u<<lane)-1)<<16),
              "A source program would be excluded at runtime");
    }
    constexpr uint32_t size=128;
    const uint32_t count=fullDirectory ? maxMaterialSources : 2055;
    const uint32_t side=fullDirectory ? 4 : 16;
    Fixture f;
    f.options.chartDensity=0;
    f.options.textureSize=side;
    std::string names,mappings,materials;
    for (uint32_t i=0;i<count;++i) {
        const auto id=std::to_string(i);
        if (i>=2) {
            if (i!=2) { names+=','; mappings+=','; }
            names+=R"({"name":"Finish )"+id+R"("})";
            mappings+=R"({"material":)"+id+R"(,"variants":[)"+std::to_string(i-2)+"]}";
        }
        if (i) materials+=',';
        materials+=R"({"name":"Paint )"+id+R"(","doubleSided":true)";
        if (fullDirectory) {
            const auto v=std::to_string(float(i+1)/(count+1));
            materials+=R"(,"alphaMode":"MASK","alphaCutoff":)"+v+R"(,"emissiveFactor":[0,1,)"+v+"]";
        } else if (i+1<count) {
            // Leave an untextured default in the last slot to exercise
            // fallback bindings next to independently textured variants.
            const auto rgb=i==0 ? "1,0,0" : i==1 ? "0,1,0" : i+2==count ? "0,0,1" :
                "0.5,"+std::to_string(float(i)/count)+",0.125";
            materials+=R"(,"emissiveTexture":{"index":0},"emissiveFactor":[1,1,1],)"
                       R"("pbrMetallicRoughness":{"baseColorFactor":[)"+rgb+",1]}";
        }
        materials+='}';
    }
    auto doc=change(model(),R"("scene":0,)",R"("scene":0,
        "extensionsUsed":["KHR_materials_variants"],
        "extensionsRequired":["KHR_materials_variants"],
        "extensions":{"KHR_materials_variants":{"variants":[)"+names+"]}},");
    doc=change(doc,firstPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0,
        "extensions":{"KHR_materials_variants":{"mappings":[)"+mappings+"]}}}");
    const auto start=doc.find(R"("materials":[)");
    doc.replace(start,doc.find(R"("textures":[)",start)-start,R"("materials":[)"+materials+"],");
    write(f.original,doc);
    auto original=f.create();
    const auto verify=[count](const cc::Library& input) {
        const auto& mesh=input.catalog().entries().front();
        check(input.materials().size()==count && input.stats().pixelStreams==count &&
              mesh.variants.size()==count-2 && mesh.variants.back().choices.front().material==count,
              "Large variant table lost a source, assignment or storage slot");
    };
    verify(*original);
    if (fullDirectory) {
        const auto index=f.root/"Bindings.cindex";
        cc::StreamPack::saveNew(*original,f.pack,index);
        original.reset();
        verify(*cc::Library::open(f.recipe));
        verify(*cc::Library::open(f.pack));
        const auto pack=cc::StreamPack::open(f.pack,index,128ull<<20);
        const auto selected=pack.prepare(scene::Document::load(f.scene),{});
        check(selected->materials().size()==count && selected->materials().back().storage.slot==count-1,
              "Indexed variant closure lost the highest material source");
        const auto plan=cc::ModelUpload::texturePlan(selected->materials(),side,{8*mips::chainBytes(side),4*side,2});
        check(plan.native && plan.source && plan.source->compactNative && plan.native->layers.size()==count &&
              plan.native->layers.back().active && plan.native->layers.back().alpha && plan.native->images.empty(),
              "Constant cutout did not retain an independently addressable native entry");
        const vk::NativeTexturePlan directory(*plan.native,count,2048,128u<<20);
        check(directory.directory.size()==size_t(count)*vk::NativeTexturePlan::layerRows,
              "The native material directory lost an entry");
        return;
    }
    original->saveNew(f.pack);
    verify(*cc::Library::open(f.pack));

    Application host({.mode=WindowMode::Offscreen});
    for (const bool streaming:{false,true}) {
        auto session=scene::Session::load(f.scene);
        const auto child=session.document().objects[1].transform.id;
        const cc::TexturePolicy policy=streaming ?
            cc::TexturePolicy{8*mips::chainBytes(side),4*side*4,4} : cc::TexturePolicy{};
        cc::RenderAssets assets(session,session.revision(),f.pack,2,{}, {},policy);
        auto geometry=assets.geometry();
        const auto& native=geometry.nativeTextures;
        check(native && native->layers.size()==count && native->layers[count-2].images[3] &&
              native->layers.back().active && geometry.lighting.rgba.empty() && bool(geometry.textures)==streaming,
              "An authored map was lost or copied to an unnecessary auxiliary array");
        // Supply the final swatch through the legacy working array to
        // exercise simultaneous native and raw bindings on the GPU.
        auto mixed=std::make_shared<NativeTextures>(*native);
        mixed->layers.back().active=false;
        geometry.nativeTextures=std::move(mixed);
        // Exercise the same mapping with an artificially small array
        // even on devices that happen to support this entire library.
        vk::WorkingLayers working(count,3,native.get(),false);
        check(working.uploadCount()==1 && working.owner(0)==count-1 && working.slot(count-1)==0,
              "Working map lost the last non-native source");
        working.overridePixels(0,true);
        working.overridePixels(1,true);
        bool full=false;
        try { working.overridePixels(2,true); }
        catch (const std::length_error&) { full=true; }
        check(full,"Explicit overrides reused a still-visible slice");
        const auto vacated=working.slot(0);
        working.overridePixels(0,false);
        working.overridePixels(count-2,true);
        check(working.slot(count-2)==vacated && working.slot(0)==vk::WorkingLayers::absent &&
              working.slot(1)!=vacated && working.slot(count-1)==0,"Reassigning an override damaged its neighbors");
        check(working.shaderLayer(float(count-2))==float(vacated) && working.shaderLayer(0)==0,
              "Voxel colors retained a released pixel override");
        RendererOptions options;
        options.validate=true;
        options.path=RenderPath::Visibility;
        options.rays=RayMode::Off;
        options.debug=DebugView::Base;
        options.ambient=AmbientMode::Off;
        options.antialiasing=AntiAliasing::Off;
        options.optics=false;
        Renderer renderer(OffscreenTarget{size,size},geometry,standard::shaders(geometry),options);
        View view{};
        view.verticalFovRadians=1.f;
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.orthographicHeight=2.5f;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.cut=view.resetTransport=true;
        view.waitForTextures=true;
        auto capture=[&](uint32_t a,uint32_t b) {
            assets.publish();
            auto pixels=renderer.renderMappedDisplay(view,assets.target());
            check(pixels.size()==size*size,"Missing large material library frame");
            for (uint32_t y=16;y<size-16;y+=3) for (uint32_t x=16;x<size-16;x+=3) {
                if (x+y>=size-3 && x+y<=size+3) continue;
                const auto color=x+y>size ? a : b;
                const auto rgb=pixels[size*y+x]&0xffffffu;
                for (auto mask:{0xffu,0xff00u,0xff0000u})
                    if ((color&mask) ? (rgb&mask)<(mask/3) : (rgb&mask)!=0)
                        throw std::runtime_error("Incorrect large-library material pixel at "+
                            std::to_string(x)+","+std::to_string(y)+" expected "+
                            std::to_string(color)+" received "+std::to_string(rgb));
            }
        };
        constexpr uint32_t r=0xff0000u,g=0xff00u,b=0xffu,w=0xffffffu;
        capture(r,g);
        session.setComponents(session.revision(),session.world().find(child),scene::Mesh{1,{count-1,count}},{},{});
        capture(b,w);
        check(renderer.textureResident(count-2),"Native detail did not remain resident");
        if (!streaming) {
            const auto& key=assets.target().geometryKey();
            std::vector<uint8_t> green(side*side*4);
            for (size_t i=0;i<green.size();i+=4) green[i+1]=green[i+3]=255;
            renderer.replaceTextureLayers(key,std::array{TexturePatch{count-2,green,{}}});
            capture(g,w);
            // The neighboring working layer stays live when its native
            // counterpart is edited and its override slot released.
            auto edit=std::make_shared<NativeTextureEdit>(NativeTextureEdit{native});
            renderer.replaceTextureLayers(key,std::array{TexturePatch{count-2,{},{},edit}});
            capture(b,w);
            renderer.replaceTextureLayers(key,std::array{TexturePatch{count-1,green,{}}});
            capture(b,g);
        }
        session.undo(session.revision());
        capture(r,g);
    }
}

// Exercise the high sampler bits on the GPU independently of the size
// of the physical image arrays. A single RGBA map has opposite red and
// alpha values, with the two UV sets selecting different texels.
inline void materialAddress() {
    using namespace cosmic;
    constexpr uint32_t count=maxMaterialSources,side=4,size=128;
    constexpr std::array<uint32_t,4> slots{32767,65535,98303,count-1};
    auto native=std::make_shared<NativeTextures>();
    native->layers.resize(count);
    for (auto& layer:native->layers) {
        layer.active=true;
        layer.factors.color={0,0,0,1};
    }
    native->images.push_back({2,1,false,[](auto dest) {
        constexpr std::array<uint8_t,12> texels{255,0,0,0, 0,0,0,255, 0,0,0,255};
        std::ranges::copy(texels,dest.begin());
    }});
    std::array<SceneMaterial,5> table{};
    for (uint32_t i=0;i<slots.size();++i) {
        auto& layer=native->layers[slots[i]];
        layer.factors.color={1,1,1,1};
        layer.factors.finish={1,0,1,1};
        layer.images[uint32_t(MaterialMap::Occlusion)]=1;
        table[i]=standard::opaque(slots[i]);
        table[i].sampling.occlusion.bits=(4u<<TextureSampler::channelShift)|TextureSampler::secondaryFlag;
    }
    table[4]=table[3];
    table[4].sampling.occlusion.bits&=~TextureSampler::secondaryFlag;
    auto stream=std::make_shared<TextureSource>();
    stream->colorSide=stream->surfaceSide=side;
    stream->bytesPerFrame=side*4;
    stream->budgetBytes=4*mips::chainBytes(side);
    stream->compactNative=true;
    stream->read=[](auto,auto,auto){throw std::runtime_error("Native maps requested a working mip");};
    constexpr std::array<uint8_t,side*side*4> pixels{};
    const std::vector<standard::TextureLayer> layers(count,standard::TextureLayer{{side,pixels},{side,pixels}});
    const auto vertex=[](float x,float y) { return Vertex{{x,y,0},{0,0,1},{.25f,.5f},{.75f,.5f}}; };
    const std::array vertices{vertex(-1,-1),vertex(1,-1),vertex(1,1),vertex(-1,1)};
    constexpr std::array<uint32_t,6> indices{0,1,2,2,3,0};
    const std::array sections{MeshRange{0,3},MeshRange{3,3}};
    const std::array meshes{standard::MeshSource{vertices,indices,sections}};
    standard::Model model(meshes,layers,table,0,{},standard::TexturePlan{2,stream,native});
    auto scene=model.createScene();
    const auto instance=scene->add(0,glm::mat4(1),std::array<uint32_t,2>{0,4});
    auto geometry=model.geometry();
    Application host({.mode=WindowMode::Offscreen});
    RendererOptions options;
    options.validate=true;
    options.path=RenderPath::Visibility;
    options.rays=RayMode::Off;
    options.ambient=AmbientMode::Off;
    options.antialiasing=AntiAliasing::Off;
    options.optics=false;
    Renderer renderer(OffscreenTarget{size,size},geometry,standard::shaders(geometry),options);
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={0,0,3};
    view.target={0,0,0};
    view.orthographicHeight=2.5f;
    view.lighting.sunLux=0;
    view.lighting.skyLux=5000;
    view.lighting.ev100=11;
    view.cut=view.resetTransport=view.waitForTextures=true;
    for (uint32_t i=0;i<slots.size();++i) {
        const auto half=i%2;
        scene->setMaterial(instance,half,i);
        scene->setMaterial(instance,1-half,4);
        const auto frame=renderer.renderMappedDisplay(view,*scene);
        check(frame.size()==size*size && renderer.textureResident(slots[i]),"High source was not resident");
        const auto brightness=[&](uint32_t p) {
            const auto v=frame[p*size+p];
            return (v&255u)+((v>>8)&255u)+((v>>16)&255u);
        };
        check(brightness(half ? 40 : 88)>brightness(half ? 88 : 40)+80,
              "Material source or occlusion selector changed during rebinding");
    }
    check(!Renderer::validationErrors(),"GPU validation errors during material addressing");
}

} // namespace content_test
