#pragma once
#include "../ContentFixture.hpp"
#include "../LinearCapture.hpp"
#include <Application/Application.hpp>
#include <Content/CharacterView.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <optional>
#include <vector>

namespace content_test {

// Seven interleaved controls share a joint, a morph and a custom
// unsigned attribute. The point, line strip and triangle use disjoint
// index ranges. Flat triangle corners remap the final three controls.
inline void animatedPrimitiveModes() {
    Fixture scene;
    std::string bytes;
    const std::array<glm::ivec2,7> pixels{{{24,24},{20,65},{124,65},{124,94},
                                           {28,185},{102,185},{28,120}}};
    for (uint32_t i=0;i<pixels.size();++i) {
        append(bytes,float(pixels[i].x)-127.5f);
        append(bytes,127.5f-float(pixels[i].y));
        append(bytes,0.f);
        append(bytes,0u);
        append(bytes,255u);
        append(bytes,100u+i);
        for (auto v:{.5f,.375f,.25f,1.f, 16.f,0.f,0.f, .25f,-.25f,.25f,0.f}) append(bytes,v);
    }
    for (uint8_t i=0;i<7;++i) append(bytes,i);
    append(bytes,uint8_t(0));
    for (auto v:{0.f,1.f, 0.f,0.f,0.f,32.f,0.f,0.f}) append(bytes,v);
    check(bytes.size()==516,"Bad mixed animation fixture");
    const auto doc=R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
        "nodes":[{"mesh":0,"skin":0},{"name":"Anchor"}],"skins":[{"joints":[1],"skeleton":1}],
        "extensionsUsed":["KHR_materials_unlit"],
        "materials":[{"extensions":{"KHR_materials_unlit":{}},"doubleSided":true}],
        "meshes":[{"primitives":[
            {"mode":0,"indices":7,"material":0,"attributes":{"POSITION":0,"JOINTS_0":1,
             "WEIGHTS_0":2,"_CONTROL":3,"COLOR_0":4},"targets":[{"POSITION":5,"COLOR_0":6}]},
            {"mode":3,"indices":8,"material":0,"attributes":{"POSITION":0,"JOINTS_0":1,
             "WEIGHTS_0":2,"_CONTROL":3,"COLOR_0":4},"targets":[{"POSITION":5,"COLOR_0":6}]},
            {"mode":4,"indices":9,"material":0,"attributes":{"POSITION":0,"JOINTS_0":1,
             "WEIGHTS_0":2,"_CONTROL":3,"COLOR_0":4},"targets":[{"POSITION":5,"COLOR_0":6}]}]}],
        "animations":[{"samplers":[{"input":10,"output":11},{"input":10,"output":10}],
            "channels":[{"sampler":0,"target":{"node":1,"path":"translation"}},
                        {"sampler":1,"target":{"node":0,"path":"weights"}}]}],
        "buffers":[{"byteLength":516}],
        "bufferViews":[{"buffer":0,"byteLength":476,"byteStride":68},
                       {"buffer":0,"byteOffset":476,"byteLength":7},
                       {"buffer":0,"byteOffset":484,"byteLength":32}],
        "accessors":[
            {"bufferView":0,"count":7,"componentType":5126,"type":"VEC3",
             "min":[-107.5,-57.5,0],"max":[-3.5,103.5,0]},
            {"bufferView":0,"byteOffset":12,"count":7,"componentType":5121,"type":"VEC4"},
            {"bufferView":0,"byteOffset":16,"count":7,"componentType":5121,"type":"VEC4","normalized":true},
            {"bufferView":0,"byteOffset":20,"count":7,"componentType":5123,"type":"VEC2"},
            {"bufferView":0,"byteOffset":24,"count":7,"componentType":5126,"type":"VEC4"},
            {"bufferView":0,"byteOffset":40,"count":7,"componentType":5126,"type":"VEC3",
             "min":[16,0,0],"max":[16,0,0]},
            {"bufferView":0,"byteOffset":52,"count":7,"componentType":5126,"type":"VEC4"},
            {"bufferView":1,"count":1,"componentType":5121,"type":"SCALAR"},
            {"bufferView":1,"byteOffset":1,"count":3,"componentType":5121,"type":"SCALAR"},
            {"bufferView":1,"byteOffset":4,"count":3,"componentType":5121,"type":"SCALAR"},
            {"bufferView":2,"count":2,"componentType":5126,"type":"SCALAR","min":[0],"max":[1]},
            {"bufferView":2,"byteOffset":8,"count":2,"componentType":5126,"type":"VEC3"}]
    })";
    const auto source=scene.root/"Controls.glb";
    write(source,glb(doc,bytes));
    cc::CharacterOptions importOptions;
    importOptions.textureSize=16;
    importOptions.chartDensity=0;
    cc::Character::open(source,importOptions)->saveNew(scene.directory);
    const auto asset=cc::Character::openPacked(scene.directory);
    const auto& mesh=*asset->library()->meshes().front().data;
    check(mesh.channels.find(0,"_CONTROL").value().component(0,0)==100 &&
          mesh.channels.find(1,"_CONTROL").value().component(10,0)==103 &&
          mesh.channels.find(2,"_CONTROL").value().component(14,0)==104,
          "Animated primitive expansion changed source controls");
    cc::CharacterView actor(*asset);
    const auto model=actor.add();
    const auto geometry=actor.geometry();
    const auto file=scene.root/"Animated.exr";
    const auto capture=cosmic::pathToUtf8(file);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={0,0,50};
    view.target={};
    view.orthographicHeight=256.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=0;
    constexpr unsigned size=256;
    for (auto rays : {cosmic::RayMode::Automatic,cosmic::RayMode::Software}) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=cosmic::RenderPath::Visibility;
        options.rays=rays;
        options.gpuSkinning=rays==cosmic::RayMode::Automatic;
        options.gi=cosmic::GlobalIllumination::Environment;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=options.multisample=false;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        uint64_t count{};
        for (bool reference : {false,true}) {
            if (reference) renderer.setPathTracing(true);
            for (auto key : {0u,2u,1u,0u}) {
                actor.sample({0,.5*key});
                check(renderer.render(view,actor.target(),capture.c_str()),"Missing animated stroke frame");
                const LinearCapture frame(file,size,size);
                // The joint moves 32 px and the morph adds another 16.
                const auto probe=[&](unsigned x,unsigned y,bool lit) {
                    x+=key*24;
                    const float t=.125f*float(key);
                    const auto expected=lit ? glm::vec3(.5f+t,.375f-t,.25f+t) : glm::vec3(0);
                    check(glm::distance(frame.rgb[y*size+x],expected)<.005f,
                          "Animated primitive position or interpolated color mismatch");
                    ++count;
                    if (reference) return;
                    const glm::vec2 uv{(float(x)+.5f)/size,(float(y)+.5f)/size};
                    const auto pick=renderer.pickDisplay({uv,count},actor.target());
                    check(pick.hit.has_value()==lit && (!lit || pick.hit->instance==model),
                          "Picking did not follow animated primitives");
                };
                probe(24,24,true); probe(25,24,false);
                probe(38,65,true); probe(38,66,false);
                probe(124,82,true); probe(51,80,false);
                probe(44,168,true); probe(94,128,false);
            }
        }
        std::cout<<"Animated primitive modes rays="<<unsigned(rays)<<" samples="<<count<<'\n';
    }
}

// Put axis-aligned strokes on pixel centers, including one isolated
// point and an open strip immediately below a closed loop. No widening
// or distance tolerance is needed to tell these primitives apart.
inline void importedPrimitiveModes() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    animatedPrimitiveModes();
    std::string bytes;
    auto vertex=[&](int x,int y) {
        append(bytes,float(x)-127.5f);
        append(bytes,127.5f-float(y));
        append(bytes,0.f);
    };
    vertex(24,22); vertex(39,77); vertex(221,71);
    vertex(74,26); vertex(192,26); vertex(51,43); vertex(51,99);
    vertex(88,58); vertex(187,58); vertex(187,93); vertex(88,93);
    vertex(88,124); vertex(187,124); vertex(187,171); vertex(88,171);
    vertex(24,211); vertex(226,211);
    vertex(34,136); vertex(34,189); vertex(67,189);
    const std::string doc=R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
        "nodes":[{"mesh":0}],"meshes":[{"primitives":[
            {"mode":0,"attributes":{"POSITION":0},"material":0},
            {"mode":1,"attributes":{"POSITION":1},"material":1},
            {"mode":2,"attributes":{"POSITION":2},"material":2},
            {"mode":3,"attributes":{"POSITION":3},"material":3},
            {"mode":1,"attributes":{"POSITION":4},"material":4}]}],
        "extensionsUsed":["KHR_materials_unlit"],
        "materials":[
            {"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},
            {"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,1]}},
            {"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]}},
            {"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]},"emissiveFactor":[0,1,0]},
            {"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,0]},"alphaMode":"MASK"},
            {"pbrMetallicRoughness":{"baseColorFactor":[0,1,1,1]},"extensions":{"KHR_materials_unlit":{}}}],
        "buffers":[{"uri":"Shape.bin","byteLength":240}],
        "bufferViews":[{"buffer":0,"byteLength":240,"byteStride":12}],
        "accessors":[
            {"bufferView":0,"byteOffset":0,"count":3,"componentType":5126,"type":"VEC3","min":[-103.5,50.5,0],"max":[93.5,105.5,0]},
            {"bufferView":0,"byteOffset":36,"count":4,"componentType":5126,"type":"VEC3","min":[-76.5,28.5,0],"max":[64.5,101.5,0]},
            {"bufferView":0,"byteOffset":84,"count":4,"componentType":5126,"type":"VEC3","min":[-39.5,34.5,0],"max":[59.5,69.5,0]},
            {"bufferView":0,"byteOffset":132,"count":4,"componentType":5126,"type":"VEC3","min":[-39.5,-43.5,0],"max":[59.5,3.5,0]},
            {"bufferView":0,"byteOffset":180,"count":2,"componentType":5126,"type":"VEC3","min":[-103.5,-83.5,0],"max":[98.5,-83.5,0]},
            {"bufferView":0,"byteOffset":204,"count":3,"componentType":5126,"type":"VEC3","min":[-93.5,-61.5,0],"max":[-60.5,-8.5,0]}]
    })";
    for (bool mixed:{false,true}) {
        Fixture scene;
        write(scene.root/"Shape.bin",bytes);
        write(scene.original,mixed ? change(doc,R"("material":4}])",R"("material":4},
            {"mode":4,"attributes":{"POSITION":5},"material":5}])") : doc);
        scene.options.chartDensity=0;
        scene.create()->saveNew(scene.pack);
        auto session=cosmic::scene::Session::load(scene.scene);
        cc::RenderAssets assets(session,session.revision(),scene.pack,2);
        const auto geometry=assets.geometry();
        assets.publish();
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={0,0,50};
        view.target={};
        view.orthographicHeight=256.f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=0;
        const auto file=scene.root/"Strokes.exr";
        const auto capture=cosmic::pathToUtf8(file);
        using Path=cosmic::RenderPath;
        using Rays=cosmic::RayMode;
        constexpr unsigned size=256;
        for (auto [path,rays]:{std::pair{Path::Forward,Rays::Off},std::pair{Path::GBuffer,Rays::Off},
                               std::pair{Path::Visibility,Rays::Off},std::pair{Path::Visibility,Rays::Automatic},
                               std::pair{Path::Visibility,Rays::Software}}) {
            cosmic::RendererOptions options;
            options.validate=true;
            options.path=path;
            options.rays=rays;
            options.gi=cosmic::GlobalIllumination::Environment;
            options.ambient=cosmic::AmbientMode::Off;
            options.antialiasing=cosmic::AntiAliasing::Off;
            options.optics=options.multisample=false;
            cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                      cosmic::standard::shaders(geometry),options);
            check(renderer.render(view,assets.target(),capture.c_str()),"Missing primitive capture");
            LinearCapture frame(file,size,size);
            struct Sample { unsigned x,y; glm::vec3 expected; };
            std::vector<Sample> samples;
            unsigned errors{};
            std::optional<cosmic::InstanceHandle> model;
            auto probe=[&](unsigned x,unsigned y,glm::vec3 expected) {
                samples.push_back({x,y,expected});
                const auto color=frame.rgb[y*size+x];
                const glm::vec2 uv{(float(x)+.5f)/size,(float(y)+.5f)/size};
                const auto pick=renderer.pickDisplay({uv,samples.size()},assets.target());
                if (pick.hit) model=pick.hit->instance;
                if (glm::distance(color,expected)<.01f && pick.hit.has_value()==(expected!=glm::vec3(0))) return;
                ++errors;
                std::cout<<"pixel "<<x<<','<<y<<" expected "<<expected.r<<','<<expected.g<<','<<expected.b
                         <<" found "<<color.r<<','<<color.g<<','<<color.b<<" hit "<<bool(pick.hit)<<'\n';
            };
            probe(24,22,{1,0,0}); probe(39,77,{1,0,0}); probe(221,71,{1,0,0});
            probe(25,22,{}); probe(24,21,{});
            probe(127,26,{0,1,0}); probe(51,72,{0,1,0}); probe(51,73,{0,1,0});
            probe(127,25,{}); probe(52,72,{}); probe(125,34,{});
            probe(120,58,{0,0,1}); probe(187,79,{0,0,1}); probe(127,93,{0,0,1});
            probe(88,78,{0,0,1}); probe(120,78,{});
            probe(120,124,{1,1,0}); probe(187,150,{1,1,0}); probe(120,171,{1,1,0});
            probe(88,150,{}); probe(120,150,{}); probe(120,211,{});
            probe(42,178,mixed ? glm::vec3(0,1,1) : glm::vec3(0));
            std::cout<<"Primitive modes mixed="<<mixed<<" path="<<unsigned(path)<<" rays="<<unsigned(rays)
                     <<" samples="<<samples.size()<<" errors="<<errors<<std::endl;
            check(!errors && model,"Imported primitive color, coverage or picking mismatch");
            if (rays==Rays::Off) continue;
            renderer.setPathTracing(true);
            for (unsigned shift:{0u,11u,0u}) {
                glm::mat4 world(1);
                world[3].x=float(shift);
                assets.target().setTransform(*model,world);
                check(renderer.render(view,assets.target(),capture.c_str()),"Missing reference primitive capture");
                LinearCapture reference(file,size,size);
                errors=0;
                for (const auto& [x,y,expected]:samples) {
                    const auto color=reference.rgb[y*size+x+shift];
                    if (glm::distance(color,expected)<.01f) continue;
                    ++errors;
                    std::cout<<"reference pixel "<<x+shift<<','<<y<<" expected "<<expected.r<<','<<expected.g<<','<<expected.b
                             <<" found "<<color.r<<','<<color.g<<','<<color.b<<'\n';
                }
                std::cout<<"Reference mixed="<<mixed<<" rays="<<unsigned(rays)<<" offset="<<shift
                         <<" samples="<<samples.size()<<" errors="<<errors<<std::endl;
                check(!errors,"Reference path lost a camera primitive");
            }
        }
    }
}

} // namespace content_test
