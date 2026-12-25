#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Assets/Panorama.hpp>
#include <Content/GraphicsAssets.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>

#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>

namespace {
using namespace content_test;

void panorama() {
    Fixture f;
    // Both rows are red on -Z, blue on +Z. One polished triangle
    // faces the viewer, so its reflection and background should oppose.
    const auto source=f.root/"Dome.hdr";
    std::string hdr="#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
    for (unsigned i=0;i<8;++i) {
        const bool negative=i%4<2;
        append(hdr,uint8_t(negative ? 192 : 0));
        append(hdr,uint8_t(0));
        append(hdr,uint8_t(negative ? 0 : 192));
        append(hdr,uint8_t(129));
    }
    write(source,hdr);
    const auto sky=cosmic::bakePanorama(source);
    auto mesh=change(model(),"0.85,0.62,0.07","1,1,1");
    write(f.original,change(mesh,R"("roughnessFactor":0.45)",R"("roughnessFactor":0.10)"));
    (void)f.create();
    fs::create_directory(f.directory/"Skies");
    const auto cube=f.directory/"Skies"/"42.cibl";
    cosmic::writePanorama(sky,cube);
    const auto restored=cosmic::Environment::load(cube);
    check(restored.header.diffuse==sky.header.diffuse && restored.radiance==sky.radiance &&
          restored.brdf==sky.brdf,"Panorama changed on disk");
    bool refused{};
    try { cosmic::writePanorama(sky,cube); }
    catch (const std::ios_base::failure&) { refused=true; }
    check(refused,"Rebaking overwrote an immutable resource");
    cosmic::Application app({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.recipe,2);
    assets.publish();
    auto geometry=assets.geometry();
    cc::GraphicsAssets files(f.directory);
    cosmic::scene::EnvironmentSettings settings;
    settings.panorama=42;
    files.validate(settings);
    cosmic::RendererOptions options;
    options.validate=true;
    options.liveEffects=true;
    options.gi=cosmic::GlobalIllumination::Environment;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    constexpr unsigned width=192,height=160;
    const auto shaders=cosmic::standard::shaders(geometry);
    cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,shaders,options);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=0;
    view.lighting.skyLux=.3f;
    view.lighting.ev100=0;
    const auto contrast=[&](float rotation) {
        view.lighting.daylight.skyRotation=rotation;
        const auto pixels=renderer.renderMappedDisplay(view,assets.target());
        const auto value=[&](unsigned x,unsigned y) {
            const auto rgb=pixels[y*width+x];
            return int(rgb>>16&255u)-int(rgb&255u);
        };
        std::cout << "Dome " << rotation << " background=" << value(96,8) << " reflection=" << value(84,68) << '\n';
        return std::pair(value(96,8),value(84,68));
    };
    const auto uniform=contrast(0);
    check(std::abs(uniform.first)<10,"Initial sky is tinted");
    check(files.apply(renderer,settings) && !files.apply(renderer,settings),"Unstable environment identity");
    auto front=contrast(0);
    auto back=contrast(std::numbers::pi_v<float>);
    check(front.first>32 && front.second<-32 && back.first<-32 && back.second>32,
          "HDR rotation lost the sky or its directional reflection");
    settings.panorama=67;
    refused=false;
    try { files.apply(renderer,settings); } catch (const std::invalid_argument&) { refused=true; }
    check(refused && contrast(0)==front,"Missing sky disturbed the last valid binding");
    settings.panorama=42;
    auto effects=options.effects();
    effects.atmosphere=true;
    renderer.setEffects(effects);
    view.lighting.daylight.atmosphere.enabled=true;
    (void)contrast(0);
    renderer.setEffects(options.effects());
    view.lighting.daylight.atmosphere.enabled=false;
    check(!files.apply(renderer,settings) && contrast(0)==front,"Switching sky models lost the panorama");
    renderer.replaceGeometry(geometry,shaders);
    check(contrast(0)==front,"A geometry update lost the scene's HDR binding");
    if (renderer.canPathTrace()) {
        renderer.setPathTracing(true);
        check(contrast(0).first>32 && contrast(std::numbers::pi_v<float>).first<-32,
              "Reference integrator lost panorama rotation");
        renderer.setPathTracing(false);
    }
    // RGBD red on +X and blue on -X. The source turns +X onto
    // world -Z. A second 2x2 level ends the chain before 1x1.
    Fixture embedded;
    auto fixture=change(model(),R"("scenes":[{"nodes":[0]}])",R"(
 "extensionsRequired":["EXT_lights_image_based"],
 "extensionsUsed":["EXT_lights_image_based"],
 "extensions":{"EXT_lights_image_based":{"lights":[{
    "intensity":0.5,"rotation":[0,0.70710678,0,0.70710678],
    "irradianceCoefficients":[[0,0,0],[0,0,0],[0,0,0],[0,0,0],[0,0,0],
                              [0,0,0],[0,0,0],[0,0,0],[0,0,0]],
    "specularImageSize":4,"specularImages":[[3,4,4,4,3,4],[5,6,6,6,5,6]]
 }]}},
 "scenes":[{"nodes":[0],"extensions":{"EXT_lights_image_based":{"light":0}}}])");
    fixture=change(fixture,R"(}],
 "buffers")",R"(},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAEklEQVR4nGP4z8DQgIwZSBcAADo5F/HBJPkJAAAAAElFTkSuQmCC"},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAEUlEQVR4nGNgYPjfgIpJFgAAGlkX8VXxttwAAAAASUVORK5CYII="},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR4nGP4z8DQAMIMMAYAOOgF/REzMMkAAAAASUVORK5CYII="},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEElEQVR4nGNgYPjfAMFQBgAw8AX9Gkcy+wAAAABJRU5ErkJggg=="}],
 "buffers")");
    write(embedded.original,fixture);
    const auto sourceLight=embedded.create();
    const auto lighting=*cosmic::scene::Document::load(embedded.scene).environment;
    sourceLight->saveNew(embedded.pack);
    const auto packed=cc::Library::open(embedded.pack);
    auto exact=cosmic::Environment::withResponse();
    const auto& sourceCube=packed->imageLights().front();
    exact.header=sourceCube.header;
    sourceCube.decode(exact.radiance);
    const auto authored=f.root/"Source.cibl";
    cosmic::writePanorama(exact,authored);
    const auto readBack=cosmic::Environment::load(authored);
    check(readBack.header.version==exact.header.version && readBack.header.diffuse==exact.header.diffuse &&
          readBack.header.rotation==exact.header.rotation && readBack.header.intensity==exact.header.intensity &&
          readBack.header.faceSize==4 && readBack.header.mipCount==2 &&
          readBack.radiance==exact.radiance && readBack.brdf==exact.brdf,
          "The environment file lost an authored sample, transform or response");
    fs::resize_file(authored,fs::file_size(authored)-1);
    reject([&]{(void)cosmic::Environment::load(authored);});
    files.validate(lighting,packed->imageLights());
    check(files.apply(renderer,lighting,packed->imageLights()) &&
          !files.apply(renderer,lighting,sourceLight->imageLights()),"Unstable image light identity");
    const auto sourceFacing=contrast(0);
    const auto reversedSky=contrast(std::numbers::pi_v<float>);
    check(sourceFacing.first>32 && sourceFacing.second<-32 &&
          reversedSky.first<-32 && reversedSky.second>32,"Source rotation or partial sky mips changed");
    reject([&]{(void)files.apply(renderer,lighting);});
    check(contrast(0)==sourceFacing,"A missing image light cleared a valid binding");
    // Editing the same source ID must reload its data. Zero intensity
    // should remove its radiance without bringing back the default sun.
    write(embedded.source/"Panel.gltf",change(fixture,R"("intensity":0.5)",R"("intensity":0)"));
    const auto dark=cc::Library::open(embedded.recipe);
    check(files.apply(renderer,lighting,dark->imageLights()) && std::abs(contrast(0).first)<5,
          "Changing only source intensity did not replace the environment");
    check(files.apply(renderer,lighting,packed->imageLights()) && contrast(0)==sourceFacing,
          "Reinstalling packed image light did not recover its sky");
    if (renderer.canPathTrace()) {
        renderer.setPathTracing(true);
        check(contrast(0).first>32 && contrast(std::numbers::pi_v<float>).first<-32,
              "Reference integrator lost image light orientation");
        renderer.setPathTracing(false);
    }
    settings.panorama=0;
    check(files.apply(renderer,settings) && contrast(0)==uniform,"Clearing the dome did not restore neutral lighting");

    // Depth labels near and far pixels with different colors. Every valid
    // prior frame reverses the labels, providing an unambiguous history
    // check without depending on HDR map filtering or the display curve.
    using Pass=cosmic::FrameProgram;
    using Op=Pass::Op;
    const Pass::Instruction code[]={
        {Op::Constant,0,0,0,{.5f,0,0,0}}, {Op::Constant,0,0,0,{0,0,.5f,0}},
        {Op::Depth}, {Op::Constant,0,0,0,glm::vec4(8)}, {Op::Step,3,2}, {Op::Lerp,1,0,4},
        {Op::Add,0,1}, {Op::History}, {Op::Subtract,6,7}, {Op::HistoryValid}, {Op::Lerp,5,8,9}
    };
    fs::create_directory(f.directory/"Passes");
    std::string bytes(Pass::header.begin(),Pass::header.end());
    for (auto node : code) append(bytes,node);
    write(f.directory/"Passes"/"17.cfx",bytes);
    settings.framePass=17;
    files.validate(settings);
    check(files.apply(renderer,settings) && !files.apply(renderer,settings),"Unstable frame pass identity");
    auto labels=contrast(0);
    check(labels.first>64 && labels.second< -64,"A custom frame pass did not separate foreground and sky depth");
    view.cut=view.resetTransport=false;
    const auto reversed=contrast(0);
    check(reversed.first< -64 && reversed.second>64 && contrast(0)==labels,
          "Frame pass lost, aliased or reordered prior output");
    view.cut=true;
    check(contrast(0)==labels,"A camera cut preserved stale frame pass output");

    // Corrupt, out-of-bounds and cyclic data must be rejected before
    // loading on the GPU. Keep the prior valid binding on every failure.
    settings.framePass=18;
    const auto invalid=[&](const std::string& data) {
        write(f.directory/"Passes"/"18.cfx",data);
        bool reader{},bind{};
        try { files.validate(settings); } catch (const std::invalid_argument&) { reader=true; }
        try { files.apply(renderer,settings); } catch (const std::invalid_argument&) { bind=true; }
        check(reader && bind && contrast(0)==labels,"Invalid frame pass changed a valid image");
    };
    invalid(bytes.substr(0,bytes.size()-1));
    std::string bad(Pass::header.begin(),Pass::header.end());
    append(bad,Pass::Instruction{Op::Add});
    invalid(bad);
    bad.resize(Pass::header.size());
    append(bad,Pass::Instruction{Op(99)});
    invalid(bad);
    bad.resize(Pass::header.size());
    append(bad,Pass::Instruction{Op::Constant,0,0,0,glm::vec4(std::numeric_limits<float>::quiet_NaN())});
    invalid(bad);
    invalid(std::string(Pass::header.size()+(Pass::limit+1)*sizeof(Pass::Instruction),'\0'));
    settings.framePass=17;
    renderer.replaceGeometry(geometry,shaders);
    check(contrast(0)==labels && !files.apply(renderer,settings),"Geometry replacement lost the frame pass");
    if (renderer.canPathTrace()) {
        renderer.setPathTracing(true);
        check(contrast(0)==labels,"A path-traced camera lost axial frame pass depth");
        renderer.setPathTracing(false);
    }
    settings.framePass=0;
    check(files.apply(renderer,settings) && contrast(0)==uniform,"Clearing the frame pass lost the original color");

    // Exercise local maps and the independent fog domain in a raster scene.
    options.rays=cosmic::RayMode::Off;
    options.gi=cosmic::GlobalIllumination::Volume;
    options.atmosphere=options.clouds=options.volumetrics=true;
    cosmic::Renderer local(cosmic::OffscreenTarget{width,height},geometry,shaders,options);
    auto& sun=view.lighting.daylight;
    sun.shadowDistance=32;
    sun.indirectDistance=16;
    sun.cloudShadowDistance=256;
    sun.rayDistance=3500;
    sun.atmosphere.enabled=true;
    sun.atmosphere.clouds.coverage=.5f;
    view.fog.extinction=.0005f;
    view.fog.radius=3600;
    view.farClip=4000;
    view.resetTransport=false;
    const auto frame=[&](float x) {
        view.eye.x=view.target.x=x;
        (void)local.renderMappedDisplay(view,assets.target());
        const auto stats=local.sceneStats();
        return stats.shadowRendered && stats.voxelLightingUpdated;
    };
    check(frame(0) && !frame(.001f) && frame(1500) && !frame(1500) && frame(0),
          "Local lighting did not follow its camera or retain settled map cells");
}
} // namespace

int main(int,char**) {
    try {
        panorama();
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during panorama checks");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
