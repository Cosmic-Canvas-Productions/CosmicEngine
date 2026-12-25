#pragma once

#include "CharacterFixture.hpp"
#include <Content/CharacterScene.hpp>
#include <Content/LevelView.hpp>
#include <Scene/CameraRig.hpp>
#include <iostream>

namespace character_test {

inline std::pair<std::string,std::string> componentCurves() {
    // No geometry or TRS tracks. Two independent owners
    // use the same camera and light definitions. A third uses an ortho
    // camera. Source order differs from the packed property directory.
    std::string bytes,views,accessors,samplers,channels;
    unsigned count{};
    auto stream=[&](std::initializer_list<float> row) {
        const auto offset=bytes.size();
        for (auto v:row) append(bytes,v);
        if (count) { views+=','; accessors+=','; }
        views+=R"({"buffer":0,"byteOffset":)"+std::to_string(offset)+
               R"(,"byteLength":)"+std::to_string(bytes.size()-offset)+"}";
        accessors+=R"({"bufferView":)"+std::to_string(count)+
            R"(,"count":2,"componentType":5126,"type":")"+(row.size()==2 ? "SCALAR" : "VEC3")+
            (count ? R"("})" : R"(","min":[0],"max":[2]})");
        return count++;
    };
    stream({0,2});
    const auto channel=[&](const std::string& path,std::initializer_list<float> row) {
        const auto index=stream(row);
        if (index>1) { samplers+=','; channels+=','; }
        samplers+=R"({"input":0,"output":)"+std::to_string(index)+"}";
        channels+=R"({"sampler":)"+std::to_string(index-1)+R"(,"target":{"path":"pointer","extensions":{
            "KHR_animation_pointer":{"pointer":")"+path+R"("}}}})";
    };
    const std::string light="/extensions/KHR_lights_punctual/lights/0/";
    channel(light+"intensity",{0,12});
    // A profile pointer must resolve its underlying glTF light reference
    // even when that index is written in exponent notation.
    channel("/nodes/0/extensions/COSMIC_light/emission/decayStart",{.25f,.75f});
    channel(light+"color",{1,0,.2f,0,.8f,.6f});
    channel(light+"range",{20,8});
    channel(light+"spot/outerConeAngle",{.4f,1.2f});
    channel(light+"spot/innerConeAngle",{.1f,.3f});
    const std::string perspective="/cameras/0/perspective/",ortho="/cameras/1/orthographic/";
    channel(perspective+"yfov",{.8f,1.6f});
    channel(perspective+"aspectRatio",{2,1});
    channel(perspective+"znear",{.2f,1.2f});
    channel(perspective+"zfar",{80,120});
    channel(ortho+"ymag",{6,10});
    channel(ortho+"xmag",{12,8});
    channel(ortho+"znear",{0,4});
    channel(ortho+"zfar",{30,90});
    channel("/nodes/2/translation",{8,0,0,12,2,-4});
    return {R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2]}],
      "nodes":[{"name":"Camera A","camera":0,"extensions":{"KHR_lights_punctual":{"light":0e0},
               "COSMIC_light":{"emission":{"decayStart":0.25}}}},
               {"name":"Camera B","camera":0,"translation":[4,0,0],"extensions":{"KHR_lights_punctual":{"light":0}}},
               {"name":"Camera C","camera":1,"matrix":[2,0,0,0,0,3,0,0,0,0,1,0,8,0,0,1]}],
      "cameras":[{"type":"perspective","perspective":{"yfov":0.8,"znear":0.2,"zfar":80,"aspectRatio":2}},
                 {"type":"orthographic","orthographic":{"xmag":12,"ymag":6,"znear":0,"zfar":30}}],
      "extensionsUsed":["KHR_lights_punctual","KHR_animation_pointer","COSMIC_light"],
      "extensionsRequired":["KHR_lights_punctual","KHR_animation_pointer","COSMIC_light"],
      "extensions":{"KHR_lights_punctual":{"lights":[
          {"type":"spot","spot":{"innerConeAngle":0.1,"outerConeAngle":0.4},
           "intensity":0,"color":[0.2,0.4,0.6],"range":20}]}},
      "buffers":[{"byteLength":)"+std::to_string(bytes.size())+R"(}],
      "bufferViews":[)"+views+R"(],"accessors":[)"+accessors+R"(],
      "animations":[{"name":"Focus","samplers":[)"+samplers+R"(],"channels":[)"+channels+R"(]},
        {"name":"Power","samplers":[{"input":0,"output":1}],"channels":[{"sampler":0,
         "target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
            "pointer":"/extensions/KHR_lights_punctual/lights/0/intensity"}}}}]}]})",std::move(bytes)};
}

inline void animatedProperties() {
    namespace sc=cosmic::scene;
    namespace ca=cosmic::animation;
    Fixture fixture;
    auto [json,bytes]=componentCurves();
    const auto source=fixture.root/"Curves.glb";
    write(source,glb(json,bytes));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto actor=cc::Character::fromLibrary(library);
    check(actor && actor->nodeTracks().size()==3 && actor->parts().empty(),
          "Property curves must activate controllers without geometry or TRS tracks");
    auto doc=sc::Document::load(fixture.scene);
    std::vector<sc::ObjectId> anchors;
    for (auto& item:doc.objects) if (item.mount && item.mount->controller()) {
        anchors.push_back(item.transform.id);
        item.scripts={170};
    }
    check(anchors.size()==3,"Shared property definitions merged distinct owners");
    const std::array<sc::AssetId,1> scripts{170};
    const auto near=[](double a,double b) { check(std::abs(a-b)<.0001,"Wrong animated camera or light scalar"); };
    auto verify=[&](cc::CharacterScene& cast,const sc::Session& scene,const ca::Rig& rig) {
        check(rig.parameters().size()==24 && rig.clips()[0].channels.size()==24 &&
              rig.clips()[1].channels.size()==2 && rig.scalarCount()==120,
              "Incorrect component bindings for shared targets");
        std::array<cc::CharacterFrame,3> frames{{
            {anchors[0],170,120,0,0},{anchors[1],170,240,0,0},{anchors[2],170,120,0,0}}};
        check(cast.sample(frames,120),"An unchanged transform hid changes to camera or light settings");
        check(cast.lights().size()==2,"Missing animated lights");
        const auto lights=cast.lights();
        near(lights[0].emission.falloff.decayStart,.5f);
        near(lights[0].range,14);
        near(lights[0].spot.inner,.2f);
        near(lights[0].spot.outer,.8f);
        near(lights[0].intensity.r,3);
        near(lights[0].intensity.g,2.4f);
        near(lights[0].intensity.b,2.4f);
        near(lights[1].intensity.r,0);
        near(lights[1].intensity.g,9.6f);
        near(lights[1].intensity.b,7.2f);
        sc::CameraRig cameras;
        cameras.capture(scene);
        cameras.sample(cast.bindings());
        const auto& shot=cameras.pose();
        near(shot.verticalFovRadians,1.2f);
        near(shot.projection.nearClip,.7f);
        near(shot.projection.farClip,100);
        near(shot.projection.aspectRatio,1.5f);
        unsigned checked{};
        for (const auto& link:cast.bindings().mounts()) if (link.camera) {
            if (link.owner==anchors[1]) {
                near(link.sample.verticalFovRadians,1.6f);
                near(link.sample.projection.farClip,120);
                ++checked;
            }
            if (link.owner==anchors[2]) {
                const auto& ortho=link.sample.projection;
                near(link.node[3].x,10);
                near(link.node[3].y,1);
                near(link.node[3].z,-2);
                near(link.node[0].x,2);
                near(link.node[1].y,3);
                near(ortho.orthographicHeight,16);
                near(ortho.aspectRatio,1.25f);
                near(ortho.nearClip,2);
                near(ortho.farClip,60);
                ++checked;
            }
        }
        check(checked==2 && !cast.sample(frames,120),"Unstable animated component playback");
        // A missing color channel blends against the original color,
        // which cannot be reconstructed from zero rest intensity.
        frames[0].secondClip=1;
        frames[0].secondTick=240;
        frames[0].mix=.5f;
        cast.sample(frames,120);
        near(cast.lights()[0].intensity.r,.35f*9);
        near(cast.lights()[0].intensity.g,.4f*9);
        near(cast.lights()[0].intensity.b,.5f*9);
        cameras.sample(cast.bindings());
        near(cameras.pose().verticalFovRadians,1);
        ca::Pose pose(rig);
        std::vector<ca::Local> locals(rig.nodes().size());
        std::vector<float> scalars(rig.scalarCount());
        pose.sample({0,1},{1,2},.5f,{},locals,scalars);
        cc::FrozenMorphPose frozen{locals.data(),scalars.data(),uint32_t(locals.size()),uint32_t(scalars.size())};
        frames[0]={anchors[0],170,0,0,ca::none,ca::none,cc::CharacterFrame::morphSnapshot,.5f,
                   &frozen,nullptr,frozen.nodes};
        cast.sample(frames,120);
        near(cast.lights()[0].intensity.r,.275f*4.5f);
        near(cast.lights()[1].intensity.g,9.6f);
        cameras.sample(cast.bindings());
        near(cameras.pose().verticalFovRadians,.9f);
        frames[0]={anchors[0],170};
        cast.sample(frames,120);
        near(cast.lights()[0].intensity.r,0);
        near(cast.lights()[0].emission.falloff.decayStart,.25f);
        near(cast.lights()[0].range,20);
        cameras.sample(cast.bindings());
        near(cameras.pose().verticalFovRadians,.8f);
    };
    const auto test=[&](const cc::Character& asset) {
        sc::Session scene(sc::Document::decode(doc.encode()));
        cc::CharacterScene cast(asset,scene,scripts);
        check(actor->clipDigest(0)==asset.clipDigest(0),"Property identity changed on round trip");
        verify(cast,scene,asset.rig());
    };
    test(*actor);
    test(*cc::Character::openEditable(fixture.recipe,actor->motionBytes(),1));
    const auto packed=fixture.root/"Curves";
    actor->saveNew(packed);
    test(*cc::Character::openPacked(packed));
    const auto pack=fixture.root/"Curves.cpack",index=fixture.root/"Curves.cindex";
    cc::StreamPack::saveNew(*library,pack,index);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    const auto motion=cc::CharacterMotion::openIndexed(stream,packed/"Motion.crig",64ull<<20);
    const auto selection=stream.prepare(doc,{});
    sc::Session scene(doc);
    cc::CharacterScene cast(*motion,*selection,3,{});
    cast.publishWithControllers(scene,scripts);
    verify(cast,scene,motion->rig());
    const auto invalid=[&](const std::string& value) {
        write(source,glb(value,bytes));
        reject([&]{(void)cc::createProject(source,fixture.root/"Invalid",fixture.options);});
    };
    invalid(change(json, R"("light":0e0)", R"("light":0.5)"));
    invalid(change(json, R"("zfar":80,)", ""));
    invalid(change(json,"/nodes/2/translation","/nodes/2/scale"));
    invalid(change(json, R"("range":20)", R"("extras":{})"));
    invalid(change(json,"/cameras/0/perspective/yfov","/cameras/0/orthographic/xmag"));
    invalid(change(json,"/cameras/0/perspective/yfov","/cameras/0/perspective/aspectRatio"));
    invalid(change(json,"/lights/0/color","/lights/1/color"));
    invalid(change(json,"/lights/0/color","/lights/0/range"));
    std::cout<<"Animated camera and light properties passed editable, packed and indexed tests\n";
}

} // namespace character_test
