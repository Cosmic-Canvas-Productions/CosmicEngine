#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Assets/Environment.hpp>
#include <Assets/TextureMips.hpp>
#include <Content/LevelView.hpp>
#include <Renderer/FrameProgram.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/TextureStreaming.hpp>
#include <Renderer/Vulkan/NativeTextures.hpp>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <chrono>
#include <iostream>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;
using Clock=std::chrono::steady_clock;
using Stage=cosmic::GeometryStage;

cosmic::RendererOptions options() {
    cosmic::RendererOptions o;
    o.validate=true;
    o.rays=cosmic::RayMode::Off;
    o.gi=cosmic::GlobalIllumination::Environment;
    o.ambient=cosmic::AmbientMode::Off;
    o.antialiasing=cosmic::AntiAliasing::Off;
    o.optics=false;
    o.viewportCapacity=4;
    o.lazyViewports=true;
    return o;
}

void largeTexture(uint32_t side) {
    Fixture f;
    f.options.textureSize=side;
    const auto index=f.root/"Game.cindex";
    uint64_t full{};
    {
        const auto source=f.create();
        full=source->stats().payloadBytes;
        cc::StreamPack::saveNew(*source,f.pack,index);
    }
    const auto pool=cc::StreamPack::open(f.pack,index,full);
    auto a=sc::Session::load(f.scene),b=sc::Session::load(f.scene);
    const auto camera=a.document().objects[2].transform.id;
    const auto panel=a.document().objects[1].transform.id;
    a.setCatalog(a.revision(),pool.catalog());
    b.setCatalog(b.revision(),pool.catalog());
    a.setComponents(a.revision(),a.world().find(panel),{},{},{});
    b.setComponents(b.revision(),b.world().find(panel),sc::Mesh{1,{2,2}},{},{});
    cc::LevelUpload initial(pool.prepare(a.document()),0);
    const auto data=initial.geometry();
    cosmic::Renderer renderer(cosmic::OffscreenTarget{128,96},data,cosmic::standard::shaders(data),options());
    cc::LevelView live(renderer,a,initial);
    cosmic::View view{};
    view.setCamera(sc::cameraPose(a,a.world().find(camera)));
    const auto empty=renderer.renderMappedDisplay(view,live.target())[48*128+64];
    cc::LevelUpload next(pool.prepare(b.document(),live.assets()),full);
    const auto levels=next.geometry();
    check(!levels.textures && levels.baseColor.size==side && levels.surface.size==side,
          "The large transfer did not receive full-resolution arrays");
    const auto textures=levels.baseColor.rgba.size()+levels.surface.rgba.size()+levels.lighting.rgba.size();
    constexpr auto budget=32ull<<20;
    uint64_t transferred{},library{};
    int chunks{};
    const auto begin=Clock::now();
    for (unsigned tick=0;;++tick) {
        const auto step=live.prepare(renderer,next,budget);
        check(tick<1000 && step.stage!=Stage::Direct && step.bytes<=budget,"Texture prefetch exceeded its frame budget");
        if (step.stage==Stage::Ready) break;
        if (step.stage==Stage::Textures) {
            transferred+=step.bytes;
            ++chunks;
        }
        if (step.stage==Stage::Library) library+=step.bytes;
        check(renderer.renderMappedDisplay(view,live.target())[48*128+64]==empty,"Unpublished pixels reached the screen");
    }
    check(transferred==textures && chunks==int((textures+budget-1)/budget),"Missing or repeated large texture data");
    check(library==levels.vertices.size_bytes()+levels.indices.size_bytes(),"Wrong mesh staging charge");
    const auto staged=Clock::now();
    live.replace(renderer,b,next);
    const auto active=Clock::now();
    check(renderer.renderMappedDisplay(view,live.target())[48*128+64]!=empty,"Prepared level did not appear");
    const auto drawn=Clock::now();
    using Milliseconds=std::chrono::duration<double,std::milli>;
    std::cout << side << "px array " << transferred << " bytes in " << chunks << " steps, preparation "
              << Milliseconds(staged-begin).count() << " ms, activation " << Milliseconds(active-staged).count()
              << " ms, first frame " << Milliseconds(drawn-active).count() << " ms\n";
}

void streamed(bool early) {
    Fixture f;
    f.options.textureSize=17;
    write(f.root/f.texture,image(maskPink));
    auto assets=f.create();
    cc::Loader loader(2);
    auto recipe=f.recipe;
    for (const auto& tint:{"0.01,0.02,0.95","0.16,0.96,0.05"}) {
        const auto stem=std::to_string(assets->meshes().size());
        const auto name=stem+".gltf";
        write(f.source/name,change(model(),"0.85,0.62,0.07",tint));
        const auto next=f.directory/(stem+".json");
        assets=loader.addSource(recipe,"Source/"+name,next,{},assets);
        recipe=next;
    }
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*assets,f.pack,index);
    const auto pool=cc::StreamPack::open(f.pack,index,assets->stats().payloadBytes);
    auto origin=sc::Session::load(f.scene);
    origin.setCatalog(origin.revision(),pool.catalog());
    sc::Document doc;
    for (const auto& mesh:assets->meshes()) {
        sc::Object tile{{++doc.lastId,0,glm::mat4(1)},"Tile",sc::Mesh{mesh.id,mesh.materials}};
        tile.transform.local[3].x=float(doc.objects.size())*8;
        doc.objects.push_back(std::move(tile));
    }
    sc::Session room(std::move(doc));
    room.setCatalog(room.revision(),pool.catalog());
    cc::LevelUpload initial(pool.prepare(origin.document()),1ull<<20);
    const auto source=initial.geometry();
    auto setup=options();
    setup.rays=cosmic::RayMode::Software;
    setup.pathTrace=true;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{96,64},source,cosmic::standard::shaders(source),setup);
    cc::LevelView live(renderer,origin,initial);
    const auto other=renderer.createViewport(64,64);
    renderer.setPathTracing(other,true);
    const auto sky=cosmic::Environment::uniform();
    renderer.setEnvironment(&sky);
    using Program=cosmic::FrameProgram;
    const Program::Instruction code[]={{Program::Op::Constant,0,0,0,{0,.2f,0,0}}};
    const Program green(code);
    renderer.setFrameProgram(&green);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={0,0,3};
    view.target={0,0,0};
    const auto draw=[&] {
        const auto color=renderer.renderMappedDisplay(view,live.target())[0];
        check(int(color>>8&255)>int(color&255)+32 && renderer.renderViewport(other,view,live.target()) &&
              renderer.viewportInfo(other).pathTracing,"A custom pass or a traced secondary view was lost");
    };
    draw();
    const cc::TexturePolicy policy{6*cosmic::mips::chainBytes(17),272,4};
    const sc::AssetId slots[]={assets->meshes().front().id};
    cc::LevelUpload next(pool.prepare(room.document(),live.assets()),1ull<<20,{},nullptr,slots,policy);
    const auto data=next.geometry();
    check(data.textures && data.textures->pinned.size()==1 && data.textures->compactNative &&
          data.nativeTextures && data.nativeTextures->layers.size()==4 &&
          std::ranges::all_of(data.nativeTextures->layers,[](const auto& layer){ return layer.active; }) &&
          data.deformation && data.baseColor.size==4,
          "Invalid streamed, deforming scene fixture");
    constexpr uint64_t budget=136;
    uint64_t bytes{},library{};
    const auto start=Clock::now();
    for (unsigned tick=0;;++tick) {
        const auto step=live.prepare(renderer,next,budget);
        check(tick<1000,"Streamed library did not complete within 1000 ticks");
        check(step.stage!=Stage::Direct,"A streamed library step required an unbudgeted direct transfer");
        check(step.bytes<=budget,"Streamed library step exceeded its byte budget");
        if (step.stage==Stage::Ready) break;
        if (step.stage==Stage::Textures) bytes+=step.bytes;
        if (step.stage==Stage::Library) {
            library+=step.bytes;
            if (early) break;
        }
        draw();
    }
    const auto mesh=data.vertices.size_bytes()+data.indices.size_bytes();
    if (early) check(library<mesh,"Early activation missed the partial mesh transfer");
    else {
        // All four layers use the native directory. The working arrays
        // need only one initialized descriptor slice, even on prefetch.
        check(bytes==4*4*8+data.lighting.rgba.size(),
              "Unexpected duplicate working texture upload");
        const auto& native=*data.nativeTextures;
        const cosmic::vk::NativeTexturePlan plan(native,uint32_t(native.layers.size()),2048,UINT32_MAX);
        auto required=mesh+plan.directory.size()*sizeof(glm::uvec4);
        for (const auto& map:native.images) required+=map.mipBytes();
        check(library>required,"Missing native texture, directory or software hierarchy staging charge");
    }
    live.replace(renderer,room,next);
    check(renderer.textureStats().pinned==4 && renderer.textureResident(data.textures->pinned.front()),
          "Activation dropped exact cutout coverage");
    live.publish(room);
    draw();
    const auto stats=renderer.textureStats();
    check(stats.resident==4 && !stats.missing && !stats.bytesUploaded && !stats.promotions,
          "Activation duplicated resident native detail");
    renderer.waitIdle();
    std::cout << (early ? "Partial" : "Complete") << " traced library " << library << " bytes, tails "
              << bytes << " bytes in " << std::chrono::duration<double>(Clock::now()-start).count() << " s\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        cosmic::Application application({.mode=cosmic::WindowMode::Offscreen});
        if (argc==2 && std::string_view(argv[1])=="--large") {
            largeTexture(2048);
            largeTexture(4096);
        } else if (argc==1) {
            streamed(true);
            streamed(false);
        } else throw std::invalid_argument("Use [--large]");
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during prefetch");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
