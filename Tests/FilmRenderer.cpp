#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/Vulkan/PipelineProbe.hpp>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>

namespace {
using namespace content_test;

struct OverlayProbe final : cosmic::vk::pipeline_jobs::Probe {
    std::atomic_uint regular{},tinted{},reference{};
    bool rejectReference{},rejectSecondOverlay{};
    void batch(size_t,unsigned,uint32_t,uint32_t,uint32_t,std::span<const uint8_t>) override {}
    void begin(size_t,std::string_view label,bool,uint64_t,uint64_t) override {
        if (label=="overlay" || label=="blended") {
            if (++regular==2 && rejectSecondOverlay)
                throw std::runtime_error("Injected overlay compilation failure");
        }
        if (label.starts_with("transmission")) ++tinted;
        if (label=="pathTrace") {
            ++reference;
            if (rejectReference) throw std::runtime_error("Injected reference compilation failure");
        }
    }
    void end(size_t,bool) noexcept override {}
};

// Compare five aligned cards in one frame. The inner left has a masked triangle
// and a solid one. The center compares clearcoat to bare black metal.
// The inner right mixes fractional coverage with transmission. The two
// outer windows face identical checkerboards to compare smooth and rough
// transmission. Unlit targets isolate all five surfaces from the backdrop.
// Four small coated swatches compare dielectric Fresnel across the full
// source range, including the sub-unity Ni used by the Wavefront adapter.
// A fifth window faces a white target behind an infinite-IOR material.
void cards(Fixture& f) {
    write(f.root/"Mask.png",image(maskDark));
    write(f.root/"Red.png",image(red));
    write(f.original,R"({
 "asset":{"version":"2.0"},
 "extensionsUsed":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_ior","KHR_materials_unlit",
                   "KHR_materials_pbrSpecularGlossiness","COSMIC_material_maps"],
 "extensionsRequired":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_ior","KHR_materials_unlit"],
 "scene":0, "scenes":[{"nodes":[0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]}],
 "nodes":[{"mesh":0,"translation":[-2.1,0,0]},{"mesh":1},{"mesh":2,"translation":[2.1,0,0]},
          {"mesh":3,"translation":[-2.1,0,-0.12]},{"mesh":3,"translation":[2.1,0,-0.12]},
          {"mesh":4,"translation":[-4.2,0,0]},{"mesh":5,"translation":[4.2,0,0]},
          {"mesh":6,"translation":[-6.3,0,-2],"scale":[1.5,1.5,1]},
          {"mesh":6,"translation":[6.3,0,-2],"scale":[1.5,1.5,1]},
          {"mesh":7,"translation":[0,-1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":3,"translation":[0,-1.648,-0.12],"scale":[0.412,0.412,1]},
          {"mesh":8,"translation":[-1.8,1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":9,"translation":[-0.6,1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":10,"translation":[0.6,1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":11,"translation":[1.8,1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":12,"translation":[-3,1.6,0],"scale":[0.4,0.4,1]},
          {"mesh":13,"translation":[3,1.6,0],"scale":[0.4,0.4,1]}],
 "meshes":[
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0},
                 {"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":3,"material":1}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":2},
                 {"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":3,"material":3}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":4}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":5}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":6}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":7}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":8}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":9}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":10}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":11}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":12}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":13}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":14}]},
  {"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":15}]}
 ],
 "materials":[
  {"name":"Tint","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0,"baseColorFactor":[1,0.12,0.02,0.25]},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1,"transmissionTexture":{"index":0}},
                 "KHR_materials_ior":{"ior":5.5}}},
  {"name":"Stencil","alphaMode":"MASK","alphaCutoff":0.5,
   "pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0,"baseColorTexture":{"index":1}},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1}}},
  {"name":"Varnish","pbrMetallicRoughness":{"baseColorFactor":[0,0,0,1]},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatRoughnessFactor":0.5,
                   "clearcoatTexture":{"index":0},"clearcoatRoughnessTexture":{"index":2}}}},
  {"name":"Bare","pbrMetallicRoughness":{"baseColorFactor":[0,0,0,1]}},
  {"name":"Blend","alphaMode":"BLEND",
   "pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0,"baseColorFactor":[1,0.12,0.02,0.45]},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1,"transmissionTexture":{"index":0}},
                 "KHR_materials_clearcoat":{"clearcoatFactor":0.4,"clearcoatNormalTexture":{"index":2,"scale":0.6}}}},
  {"name":"White","doubleSided":true,"extensions":{"KHR_materials_unlit":{}}},
  {"name":"Smooth","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0,"metallicRoughnessTexture":{"index":0}},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1}}},
  {"name":"Frosted","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.44},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1},"KHR_materials_ior":{"ior":0.6}}},
  {"name":"Checker","doubleSided":true,"pbrMetallicRoughness":{"baseColorTexture":{"index":1}},
   "extensions":{"KHR_materials_unlit":{}}},
  {"name":"Mirror","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.35},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1},"KHR_materials_ior":{"ior":0}}},
  {"name":"Low","pbrMetallicRoughness":{"metallicFactor":0,"baseColorFactor":[0,0,0,1],"roughnessFactor":0.6},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.2,"clearcoatRoughnessFactor":0.55},"KHR_materials_ior":{"ior":0.6}}},
  {"name":"High","pbrMetallicRoughness":{"metallicFactor":0,"baseColorFactor":[0,0,0,1],"roughnessFactor":0.6},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.2,"clearcoatRoughnessFactor":0.55},"KHR_materials_ior":{"ior":5.5}}},
  {"name":"Infinite","pbrMetallicRoughness":{"metallicFactor":0,"baseColorFactor":[0,0,0,1],"roughnessFactor":0.6},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.2,"clearcoatRoughnessFactor":0.55},"KHR_materials_ior":{"ior":0}}},
  {"name":"Inverse","pbrMetallicRoughness":{"metallicFactor":0,"baseColorFactor":[0,0,0,1],"roughnessFactor":0.6},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.2,"clearcoatRoughnessFactor":0.55},"KHR_materials_ior":{"ior":1.66666667}}},
  {"name":"Warm","extensions":{
    "KHR_materials_pbrSpecularGlossiness":{"diffuseFactor":[0,0,0,1],"specularFactor":[1,0,0],"glossinessFactor":0.3},
    "KHR_materials_clearcoat":{"clearcoatFactor":0.65,"clearcoatRoughnessFactor":0.55},
    "COSMIC_material_maps":{"metallicFactor":0.42}}},
  {"name":"Cool","extensions":{
    "KHR_materials_pbrSpecularGlossiness":{"diffuseFactor":[0,0,0,1],"specularFactor":[0,0,1],"glossinessFactor":0.3},
    "KHR_materials_clearcoat":{"clearcoatFactor":0.65,"clearcoatRoughnessFactor":0.55},
    "COSMIC_material_maps":{"metallicFactor":0.42}}}
 ],
 "textures":[{"source":0},{"source":1},{"source":2}],
 "images":[{"uri":"Red.png"},{"uri":"Mask.png"},{"uri":"Tex%20%C3%A9.png"}],
 "buffers":[{"uri":"Shape.bin","byteLength":76}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":64,"byteStride":16},
                {"buffer":0,"byteOffset":64,"byteLength":12}],
 "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
              {"bufferView":0,"byteOffset":12,"count":4,"normalized":true,"componentType":5123,"type":"VEC2"},
              {"bufferView":1,"count":3,"componentType":5123,"type":"SCALAR"},
              {"bufferView":1,"byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
              {"bufferView":1,"count":6,"componentType":5123,"type":"SCALAR"}]
})");
}

constexpr unsigned width=576,height=192;

void measure(std::span<const uint32_t> pixels,bool lit) {
    unsigned tint{},green{},neutral{},blendRed{},blendBlue{},coat{},bare{};
    for (unsigned y=60;y<132;++y) for (unsigned x=0;x<384;++x) {
        const auto p=pixels[y*width+x+(width-384)/2];
        const auto r=(p>>16)&255u,g=(p>>8)&255u,b=p&255u;
        if (x>=64 && x<136) {
            tint+=r>g+32 && g>=b;
            green+=g>std::max(r,b)+32;
            neutral+=std::min({r,g,b})>92 && std::max({r,g,b})<std::min({r,g,b})+10;
        } else if (x>=248 && x<320) {
            blendRed+=r;
            blendBlue+=b;
        } else if (x>=156 && x<228) {
            if (x+y>292) coat+=g;
            if (x+y<284) bare+=g;
        }
    }
    std::cout << "Tint=" << tint << " green=" << green << " neutral=" << neutral
              << " blend red=" << blendRed << " blue=" << blendBlue
              << " coat=" << coat << " bare=" << bare << std::endl;
    auto patch=[&](unsigned cx,unsigned cy,unsigned shift=8) {
        int sum{};
        for (auto y=cy-8;y<=cy+8;++y) for (auto x=cx-8;x<=cx+8;++x)
            sum+=int((pixels[y*width+x]>>shift)&255u);
        return sum/289;
    };
    if (lit) {
        const int low=patch(209,26),high=patch(262,26),infinite=patch(314,26),inverse=patch(367,26);
        std::cout << "Coated Fresnel " << low << " / " << high << " / " << infinite << " / " << inverse << std::endl;
        const int warm=patch(156,26,16)-patch(156,26,0);
        const int cool=patch(420,26,0)-patch(420,26,16);
        std::cout << "Coated RGB reflectance " << warm << " / " << cool << std::endl;
        check(warm>24 && cool>24,"A clearcoat or independent metallic layer replaced the authored RGB reflectance");
        check(std::abs(low-inverse)<12 && high>low+20 && infinite>low+35,
              "Sub-unity, high or infinite IOR changed under the clearcoat");
        check(coat>bare+14000,"Clearcoat did not reflect the frontal light above the dark metal");
    } else {
        check(patch(288,166)<2,"An infinite-IOR mirror leaked the unlit white target");
        // Correlation with the authored pattern distinguishes a genuinely
        // blurred image from noisy reference samples or a missing pane.
        const double radius=height/(8*std::tan(.5));
        int smooth{},rough{},energy{};
        for (unsigned y=60;y<132;++y) for (unsigned x=68;x<139;++x) {
            const int u=int((double(x)+.5-width/2+5.2*radius)*8/radius);
            const int v=int((double(y)+.5-height/2+radius)*8/radius);
            const int sign=(u+v)%2 ? 1 : -1;
            smooth+=sign*int((pixels[y*width+x]>>8)&255u);
            const auto g=int((pixels[y*width+width-x-1]>>8)&255u);
            rough+=sign*g;
            energy+=g;
        }
        std::cout << "Checker contrast " << smooth << " / " << rough << " frosted green=" << energy << std::endl;
        check(std::abs(smooth)>24000 && std::abs(rough)*3<std::abs(smooth) && energy>100000,
              "Rough transmission failed to blur checker detail while preserving the background");
        check(tint>1000 && green>300 && neutral>300,"Transmission lost its RGB tint or alpha mask");
        check(blendRed>blendBlue+15000 && blendBlue>240000,
              "Alpha blend no longer combines coverage with per-channel transmission");
        check(coat<10000 && bare<10000,"An unlit target illuminated an adjacent object");
    }
}

// A zero-coverage fragment must preserve every channel of the destination.
// Compare the interior of a single triangle against hiding its instance.
// Keep the positive control and restoration at the exact same screen pixels.
void zeroCoverage(cosmic::Renderer& renderer,cosmic::RenderScene& world,const cosmic::Geometry& geometry,
                  const cosmic::View& view,uint32_t material,unsigned stride,unsigned x,unsigned y) {
    using namespace cosmic;
    const auto packets=world.draws();
    const auto packet=std::ranges::find(packets,material,&Draw::materialIndex);
    check(packet!=packets.end() && packet->alphaBlend && geometry.nativeTextures,
          "Expected a native blended material for the coverage probe");
    const auto slot=packet->instanceSlot;
    const InstanceHandle handle{world.id(),slot,world.records()[slot].identity.y};
    const auto layer=uint32_t(world.materials()[material].parameters.x);
    auto capture=[&] {
        const auto pixels=renderer.renderMappedDisplay(view,world);
        std::array<uint32_t,16*16> patch{};
        for (unsigned j=0;j<16;++j)
            for (unsigned i=0;i<16;++i)
                patch[16*j+i]=pixels[(y+j)*stride+x+i];
        return patch;
    };
    auto apply=[&](std::shared_ptr<const NativeTextures> source) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=std::move(source);
        renderer.replaceTextureLayers(world.geometryKey(),std::array{TexturePatch{layer,{},{},edit}});
    };
    const auto visible=capture();
    world.setVisible(handle,false);
    const auto hidden=capture();
    check(visible!=hidden,"The coverage probe did not see the original layer");
    world.setVisible(handle,true);
    auto transparent=std::make_shared<NativeTextures>(*geometry.nativeTextures);
    transparent->layers.at(layer).factors.color[3]=0;
    apply(transparent);
    check(capture()==hidden,"A zero-coverage layer affected the backdrop");
    apply(geometry.nativeTextures);
    check(capture()==visible,"Restoring fractional coverage changed visible shading");
}

// Keep the pane entirely outside the measured camera patch but centered
// on the receiver's solar rays. The only route from a map edit to these
// pixels is the incident light, independent of the backdrop compositor.
void transmissionShadow(cosmic::Renderer& renderer,cosmic::RenderScene& world,
                        const cosmic::Geometry& geometry,cosmic::View view) {
    using namespace cosmic;
    constexpr uint32_t pane=6,receiver=10;
    const auto packets=world.draws();
    const auto instance=[&](uint32_t material) {
        const auto packet=std::ranges::find(packets,material,&Draw::materialIndex);
        check(packet!=packets.end(),"Missing a transmission shadow card");
        const auto slot=packet->instanceSlot;
        return InstanceHandle{world.id(),slot,world.records()[slot].identity.y};
    };
    const auto window=instance(pane),target=instance(receiver);
    for (const auto& record:world.records())
        if (record.visible() && record.identity.x!=window.slot && record.identity.x!=target.slot)
            world.setVisible({world.id(),record.identity.x,record.identity.y},false);
    glm::mat4 towardReceiver(1);
    towardReceiver[0].x=towardReceiver[2].z=-1;
    towardReceiver[3]={1.5f,0,1.5f,1};
    world.setTransform(window,towardReceiver);
    world.setTransform(target,glm::mat4(1));
    view.lighting.daylight.direction={1,0,1};
    view.lighting.sunLux=120;
    const auto layer=uint32_t(world.materials()[pane].parameters.x);
    const auto id=geometry.nativeTextures->layers.at(layer).images[uint32_t(MaterialMap::Surface)];
    check(id && geometry.nativeTextures->images.at(id-1).mipBytes()==4,"Expected a one-texel packed surface");
    const auto capture=[&](float metallic,uint8_t blueChannel) {
        auto source=std::make_shared<NativeTextures>(*geometry.nativeTextures);
        source->layers[layer].factors.finish[1]=metallic;
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=std::move(source);
        edit->images.push_back({id-1,{0,0,blueChannel,255}});
        renderer.replaceTextureLayers(world.geometryKey(),std::array{TexturePatch{layer,{},{},edit}});
        const auto pixels=renderer.renderMappedDisplay(view,world);
        std::array<uint32_t,12*12> center{};
        for (unsigned j=0;j<12;++j)
            for (unsigned i=0;i<12;++i)
                center[12*j+i]=pixels[(height/2-6+j)*width+width/2-6+i];
        return center;
    };
    const auto dielectric=capture(0,255);
    check(capture(1,0)==dielectric,"Zero metallic factor and zero mapped metal gave different shadows");
    const auto blocked=capture(1,255);
    const auto green=[](uint32_t pixel) { return (pixel>>8)&255u; };
    for (size_t i=0;i<blocked.size();++i)
        check(green(dielectric[i])>green(blocked[i])+8,"A metallic pane did not block the transmitted light");
    check(capture(0,255)==dielectric,"Restoring the dielectric factor failed to restore its shadow");
}

void verify(cosmic::RayMode backend) {
    using namespace cosmic;
    Fixture f;
    cards(f);
    f.options.chartDensity=0;
    f.create()->saveNew(f.pack);
    Application host({.mode=WindowMode::Offscreen});
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto materials=assets.target().materials();
    check(geometry.transmissiveMaterials && !geometry.prewarmOverlays && geometry.nativeTextures &&
          materials.size()==16 && materials[0].transmission && materials[1].needsCoverageTest() &&
          materials[4].transmission && materials[4].parameters.z==1,
          "The packed surfaces lost their transmission, mask or opacity mode");
    const auto& layers=geometry.nativeTextures->layers;
    const auto& tint=layers[uint32_t(materials[0].parameters.x)];
    const auto& coat=layers[uint32_t(materials[2].parameters.x)];
    const auto& blend=layers[uint32_t(materials[4].parameters.x)];
    check(tint.images[uint32_t(MaterialMap::Transmission)] && tint.factors.film.ior==5.5f &&
          coat.images[uint32_t(MaterialMap::Coat)] && coat.images[uint32_t(MaterialMap::CoatRoughness)] &&
          coat.factors.film.roughness==.5f && blend.images[uint32_t(MaterialMap::CoatNormal)] &&
          blend.factors.film.normalScale==.6f,"Film maps or factors changed while cooking or uploading");
    assets.publish();
    for (auto path:{RenderPath::Forward, RenderPath::GBuffer, RenderPath::Visibility}) {
        if (backend!=RayMode::Off && path!=RenderPath::Visibility) continue;
        RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=backend;
        options.pipelineWorkers=2;
        options.viewportCapacity=1;
        options.ambient=AmbientMode::Off;
        options.antialiasing=AntiAliasing::Off;
        options.optics=false;
        OverlayProbe probe;
        vk::pipeline_jobs::Observe observe(probe);
        auto stages=standard::shaders(geometry);
        std::vector<uint32_t> hardware(stages.rays.reference.begin(),stages.rays.reference.end());
        std::vector<uint32_t> software(stages.software.reference.begin(),stages.software.reference.end());
        stages.rays.reference=hardware;
        stages.software.reference=software;
        Renderer renderer(OffscreenTarget{width,height},geometry,stages,options);
        std::ranges::fill(hardware,0u);
        std::ranges::fill(software,0u);
        View view{};
        view.verticalFovRadians=1.f;
        view.eye={0,0,4};
        view.target={};
        view.cut=view.resetTransport=true;
        view.lighting.skyLux=view.lighting.emissionScale=0;
        view.lighting.ev100=0;
        view.lighting.daylight.direction={0,.01f,1};
        auto compare=[&] {
            view.lighting.sunLux=0;
            measure(renderer.renderMappedDisplay(view,assets.target()),false);
            view.lighting.sunLux=12;
            measure(renderer.renderMappedDisplay(view,assets.target()),true);
        };
        std::cout << "Path " << unsigned(path) << std::endl;
        compare();
        // The transmitting BLEND card sits over an unlit white target.
        view.lighting.sunLux=0;
        zeroCoverage(renderer,assets.target(),geometry,view,4,width,372,88);
        std::cout << "Transmission pipelines " << probe.tinted.load() << std::endl;
        check(probe.regular==0 && (probe.tinted==1 || probe.tinted==3),
              "Transmission-only geometry built an unused blend pipeline or skipped a color channel");
        const auto memory=renderer.memoryStats();
        auto allocated=[&](std::string_view name) {
            return std::ranges::any_of(memory.attachments,[&](const AttachmentMemory& item) {
                return item.name==name && item.images && item.bytes;
            });
        };
        check(allocated("Transmission backdrop") && allocated("Clearcoat")==(path!=RenderPath::Forward),
              "The camera did not account for its transmission or conditional clearcoat storage");
        check(!probe.reference,"The realtime renderer compiled an unused reference integrator");
        if (backend!=RayMode::Off && renderer.canPathTrace()) {
            try {
                renderer.setPathTracing(ViewportHandle{},true);
                check(false,"Invalid reference viewport accepted");
            } catch (const std::invalid_argument&) {}
            check(!probe.reference,"Expired viewport started a reference compile");
            auto secondary=renderer.createViewport(64,64);
            probe.rejectReference=true;
            bool failed=false;
            try { renderer.setPathTracing(true); }
            catch (const std::runtime_error&) { failed=true; }
            check(failed && probe.reference==1 && renderer.canPathTrace(),"Failed integrator cannot be retried");
            probe.rejectReference=false;
            compare();
            renderer.setPathTracing(secondary,true);
            renderer.setPathTracing(true);
            renderer.setPathTracing(false);
            renderer.setPathTracing(true);
            renderer.destroyViewport(secondary);
            check(probe.reference==2,"Viewports compiled the same reference integrator twice");
            std::cout << "Reference" << std::endl;
            compare();
            renderer.setPathTracing(false);
        }
        if (backend!=RayMode::Off && renderer.info().rays!=RayMode::Off)
            transmissionShadow(renderer,assets.target(),geometry,view);
    }
}
// A later material table can still use ordinary alpha blending. Destroy
// the caller's shader buffers before the first frame and compile only once.
void delayedOverlay() {
    using namespace cosmic;
    Fixture f;
    f.options.chartDensity=0;
    auto doc=model();
    constexpr std::string_view old=R"("alphaMode":"MASK","alphaCutoff":0.2)";
    doc.replace(doc.find(old),old.size(),R"("alphaMode":"BLEND")");
    // The blend table must work for all three primitive widths.
    doc=change(doc,secondPart,std::string(secondPart)+R"(,
        {"mode":0,"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0},
        {"mode":1,"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0})");
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    Application host({.mode=WindowMode::Offscreen});
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    auto geometry=assets.geometry();
    check(geometry.prewarmOverlays && !geometry.transmissiveMaterials,"An ordinary blend lost its prewarm hint");
    geometry.prewarmOverlays=false;
    assets.publish();
    RendererOptions options;
    options.validate=true;
    options.path=RenderPath::Visibility;
    options.rays=RayMode::Off;
    options.gi=GlobalIllumination::Environment;
    options.ambient=AmbientMode::Off;
    options.antialiasing=AntiAliasing::Off;
    options.optics=false;
    OverlayProbe probe;
    vk::pipeline_jobs::Observe observe(probe);
    auto renderer=[&] {
        auto stages=standard::shaders(geometry);
        std::vector<uint32_t> vertex(stages.vertex.begin(),stages.vertex.end());
        std::vector<uint32_t> fragment(stages.fragment.begin(),stages.fragment.end());
        stages.vertex=vertex;
        stages.fragment=fragment;
        return std::make_unique<Renderer>(OffscreenTarget{128,128},geometry,stages,options);
    }();
    check(!probe.regular && !probe.tinted,"Unexpected eager overlay compilation");
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.cut=view.resetTransport=true;
    probe.rejectSecondOverlay=true;
    bool failed=false;
    try { (void)renderer->renderMappedDisplay(view,assets.target()); }
    catch (const std::runtime_error&) { failed=true; }
    check(failed && probe.regular>=2,"Missing partial overlay compilation failure");
    probe.rejectSecondOverlay=false;
    probe.regular=0;
    for (unsigned frame=0;frame<2;++frame) {
        auto pixels=renderer->renderMappedDisplay(view,assets.target());
        check(!pixels.empty() && probe.regular==3 && !probe.tinted,
              "The first ordinary blend failed to build and reuse its pipeline");
    }
    // Sample the blended triangle to the right of the shared diagonal.
    zeroCoverage(*renderer,assets.target(),geometry,view,0,128,80,56);
    const auto memory=renderer->memoryStats();
    check(std::ranges::none_of(memory.attachments,[](const AttachmentMemory& item) {
        return item.name=="Transmission backdrop" || item.name=="Clearcoat";
    }),"A plain scene allocated coating or transmission images");
}
} // namespace

int main(int argc,char** argv) {
    try {
        auto backend=cosmic::RayMode::Off;
        if (argc>1) {
            const std::string_view mode(argv[1]);
            if (mode=="--rays") backend=cosmic::RayMode::Automatic;
            else if (mode=="--software") backend=cosmic::RayMode::Software;
            else throw std::invalid_argument("Use [--rays|--software]");
        }
        verify(backend);
        if (backend==cosmic::RayMode::Off) delayedOverlay();
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during film coverage checks");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
