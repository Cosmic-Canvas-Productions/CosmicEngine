#pragma once
#include "../ContentFixture.hpp"
#include "../LinearCapture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <vector>

namespace content_test {

// Parallel red and green beams illuminate a flat card from the front.
// Rotate the green light toward a small screen above the receiver. Its
// shadow should cross the origin while the red light stays unobstructed.
inline void importedDirectionalLights() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    Fixture f;
    std::string bytes;
    for (float v:{-2.f,-2.f,0.f, 2.f,-2.f,0.f, 2.f,2.f,0.f, -2.f,2.f,0.f})
        append(bytes,v);
    for (int i:{0,1,2,2,3,0}) append(bytes,uint16_t(i));
    write(f.root/"Card.bin",bytes);
    write(f.original,R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2,3,4]}],
        "nodes":[
            {"mesh":0},
            {"mesh":1,"translation":[0.6,0,0.6],"scale":[0.09,0.09,0.09]},
            {"name":"Red","translation":[-91000,0,-10],"extensions":{"KHR_lights_punctual":{"light":0}}},
            {"name":"Green","translation":[25000,321,100],"extensions":{"KHR_lights_punctual":{"light":1}}},
            {"name":"Away","rotation":[0,1,0,0],"extensions":{"KHR_lights_punctual":{"light":2}}}],
        "extensionsUsed":["KHR_lights_punctual"],"extensionsRequired":["KHR_lights_punctual"],
        "extensions":{"KHR_lights_punctual":{"lights":[
            {"type":"directional","intensity":4,"color":[1,0,0]},
            {"type":"directional","intensity":2,"color":[0,1,0]},
            {"type":"directional","intensity":8,"color":[0,0,1]}]}},
        "meshes":[
            {"name":"Card","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]},
            {"name":"Screen","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":1}]}],
        "materials":[
            {"pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":1}},
            {"doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0,0,0,1],"metallicFactor":1}}],
        "buffers":[{"uri":"Card.bin","byteLength":60}],
        "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12}],
        "accessors":[
            {"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-2,-2,0],"max":[2,2,0]},
            {"bufferView":1,"count":6,"componentType":5123,"type":"SCALAR","min":[0],"max":[3]}]
    })");
    f.options.chartDensity=0;
    f.create()->saveNew(f.pack);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    assets.publish();
    const auto lights=assets.lights();
    check(lights.size()==3 && std::ranges::all_of(lights,[](const auto& v){return v.directional;}),
          "Published directional light rig missing");
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={0,0,4};
    view.target={};
    view.orthographicHeight=2.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=0;
    const auto file=f.root/"Card.exr";
    const auto output=cosmic::pathToUtf8(file);
    using Path=cosmic::RenderPath;
    using Rays=cosmic::RayMode;
    constexpr unsigned size=192;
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
        for (bool reference:{false,true}) {
            if (reference) {
                if (rays==Rays::Off) continue;
                check(renderer.canPathTrace(),"Missing directional reference renderer");
                renderer.setPathTracing(true);
            }
            std::vector<cosmic::PointLight> rig(lights.begin(),lights.end());
            view.lighting.points=rig;
            auto green=std::ranges::find_if(rig,[](const auto& v){return v.intensity.g>0;});
            check(green!=rig.end(),"Green directional light lost");
            const auto beam=*green;
            const auto redAt=std::ranges::find_if(rig,[](const auto& v){return v.intensity.r>0;});
            check(redAt!=rig.end(),"Red directional light lost");
            const auto redBeam=*redAt;
            for (int step=0;step<10;++step) {
                if (step==6) {
                    rig.assign(260,cosmic::PointLight{});
                    rig[31]=redBeam;
                    rig[259]=beam;
                    green=rig.begin()+259;
                    green->intensity.g*=2;
                    view.lighting.points=rig;
                }
                if (step==7) green->spot.direction=glm::normalize(glm::vec3(-1,0,-1));
                if (step==8) {
                    // One energy-normalized contribution in every page.
                    for (size_t i:{63u,64u,159u,224u,259u}) {
                        rig[i]=beam;
                        rig[i].intensity.g*=.4f;
                    }
                }
                if (step==9) {
                    rig.assign({redBeam,beam});
                    view.lighting.points=rig;
                }
                if (step==3) {
                    green->directional=false;
                    green->position={0,0,1};
                    green->sourceRadius=green->range=0;
                }
                if (step==4) green->position.z=2;
                if (step==5) green->range=2.5f;
                if (step==1) green->intensity.g*=2;
                if (step==2) green->spot.direction=glm::normalize(glm::vec3(-1,0,-1));
                check(renderer.render(view,assets.target(),output.c_str()),"Missing directional capture");
                LinearCapture image(file,size,size);
                auto mean=[&](unsigned x,unsigned y) {
                    glm::vec3 sum{};
                    for (unsigned j=y-6;j<y+6;++j) for (unsigned i=x-6;i<x+6;++i)
                        sum+=image.rgb[j*size+i];
                    return sum/144.f;
                };
                auto middle=mean(96,96),left=mean(48,96),right=mean(144,144);
                std::cout<<"Directional path="<<unsigned(path)<<" rays="<<unsigned(rays)
                         <<" reference="<<reference<<" step="<<step<<" center="<<middle.r<<','
                         <<middle.g<<','<<middle.b<<" left="<<left.r<<','<<left.g<<','<<left.b
                         <<" right="<<right.r<<','<<right.g<<','<<right.b<<std::endl;
                for (auto sample:{left,right,middle}) {
                    check(sample.r>.2f && sample.b<.01f*sample.r,"Front and reverse beams confused");
                    if (step<2 || step==6 || step>=8)
                        check(std::abs(sample.g/sample.r-((step==0 || step==9) ? .5f : 1.f))<.035f,
                              "Parallel beam additivity or RGB scale changed");
                }
                if (step>=3 && step<=5) {
                    // Same neutral surface, position and normal as the red
                    // reference. With z doubled the green channel falls to
                    // 1/4, then the 2.5 m cutoff contributes 1-(2/2.5)^4.
                    const float expected=step==3 ? 1.f : step==4 ? .25f : .1476f;
                    check(std::abs(middle.g/middle.r-expected)<.025f,
                          "Inverse-square decay or finite light cutoff changed");
                }
                check(std::abs(middle.r-left.r)<.03f*left.r && std::abs(right.r-left.r)<.03f*left.r,
                      "Directional irradiance depends on receiver distance");
                if (step==2 || step==7) {
                    check(left.g>.4f*left.r && left.g<.95f*left.r && std::abs(left.g-right.g)<.04f*left.g,
                          "Rotated directional beam lost its angle or uniformity");
                    if (reference) check(middle.g<.04f*left.g && middle.r>.95f*left.r,
                                         "Shadow of an angled directional beam missed the screen");
                }
            }
        }
        view.lighting.points={};
    }
}

} // namespace content_test
