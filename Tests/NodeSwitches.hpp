#pragma once

#include "CharacterFixture.hpp"
#include <Content/CharacterScene.hpp>
#include <Content/LevelView.hpp>
#include <Content/ModelInteraction.hpp>

#include <iostream>

namespace character_test {

inline std::pair<std::string,std::string> switchDocument(bool animated) {
    std::string bytes;
    for (int v:{0,1,2,-1,-1,0,1,-1,0,0,1,0}) append(bytes,float(v));
    // Nonzero bytes including 255 and 2 must both evaluate to true.
    for (int v:{0,255,2,0, 7,1,0,0, 2,0,1,0}) bytes+=char(v);
    std::string source=R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,3]}],
      "extensionsUsed":["KHR_node_visibility","KHR_node_selectability","KHR_node_hoverability","KHR_lights_punctual"],
      "extensionsRequired":["KHR_node_visibility","KHR_node_selectability","KHR_node_hoverability"],
      "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","intensity":3},{"type":"point","intensity":2}]}},
      "cameras":[{"type":"perspective","perspective":{"yfov":0.8,"znear":0.1}}],
      "nodes":[{"name":"Gate","children":[1],"extensions":{"KHR_node_visibility":{"visible":false},
                 "KHR_node_selectability":{},"KHR_node_hoverability":{}}},
               {"name":"Inner","children":[2],"extensions":{"KHR_node_visibility":{}}},
               {"name":"Front","mesh":0,"camera":0,"extensions":{"KHR_lights_punctual":{"light":0}}},
               {"name":"Rear","mesh":0,"translation":[0,0,-1],"extensions":{"KHR_lights_punctual":{"light":1},
                 "KHR_node_hoverability":{"hoverable":false}}}],
      "meshes":[{"name":"Triangle","primitives":[{"attributes":{"POSITION":1},"material":0}]}],
      "materials":[{"name":"Face"}],
      "buffers":[{"byteLength":60}],
      "bufferViews":[{"buffer":0,"byteLength":12},{"buffer":0,"byteOffset":12,"byteLength":36},
        {"buffer":0,"byteOffset":48,"byteLength":3},{"buffer":0,"byteOffset":52,"byteLength":3},
        {"buffer":0,"byteOffset":56,"byteLength":3}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"SCALAR","min":[0],"max":[2]},
        {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
        {"bufferView":2,"componentType":5121,"count":3,"type":"SCALAR"},
        {"bufferView":3,"componentType":5121,"count":3,"type":"SCALAR"},
        {"bufferView":4,"componentType":5121,"count":3,"type":"SCALAR"}])";
    if (animated) {
        source=change(source,R"("extensionsUsed":[)",R"("extensionsUsed":["KHR_animation_pointer",)");
        source+=R"(,"animations":[{"name":"Gate","samplers":[
            {"input":0,"output":2,"interpolation":"STEP"},{"input":0,"output":3,"interpolation":"STEP"},
            {"input":0,"output":4,"interpolation":"STEP"}],"channels":[
            {"sampler":0,"target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
                "pointer":"/nodes/0/extensions/KHR_node_visibility/visible"}}}},
            {"sampler":1,"target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
                "pointer":"/nodes/1/extensions/KHR_node_visibility/visible"}}}},
            {"sampler":2,"target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
                "pointer":"/nodes/0/extensions/KHR_node_selectability/selectable"}}}},
            {"sampler":1,"target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
                "pointer":"/nodes/0/extensions/KHR_node_hoverability/hoverable"}}}}]}])";
    }
    source+="}";
    return {source,bytes};
}

inline void markerInteractions() {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Marker.glb";
    std::string bytes;
    for (int v:{-1,0,0,1,0,0,0,2,0}) append(bytes,float(v));
    write(source,glb(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
      "extensionsUsed":["KHR_node_visibility","KHR_node_hoverability","COSMIC_node_visibility"],
      "extensionsRequired":["KHR_node_visibility","KHR_node_hoverability","COSMIC_node_visibility"],
      "nodes":[{"name":"Hidden","children":[1],"extensions":{"KHR_node_visibility":{"visible":false},
                "KHR_node_hoverability":{"hoverable":false}}},
               {"name":"Independent","mesh":0,"scale":[-2,1,1],
                "extensions":{"COSMIC_node_visibility":{"value":0.125,"inherit":false}}}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0},"mode":1},{"attributes":{"POSITION":1},"mode":0}]}],
      "buffers":[{"byteLength":36}],
      "bufferViews":[{"buffer":0,"byteLength":24},{"buffer":0,"byteOffset":24,"byteLength":12}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"VEC3","min":[-1,0,0],"max":[1,0,0]},
        {"bufferView":1,"componentType":5126,"count":1,"type":"VEC3","min":[0,2,0],"max":[0,2,0]}]})",bytes));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    auto doc=sc::Document::load(fixture.scene);
    sc::Session scene(doc);
    cc::ModelUpload model;
    model.build(library);
    model.bound.publish(scene);
    const auto it=std::ranges::find(doc.objects,std::string("Independent"),&sc::Object::name);
    check(it!=doc.objects.end() && it->nodeFlags==sc::Object::independentVisibility,
          "Independent visibility was lost while saving the scene");
    const auto id=it->transform.id;
    auto& view=*model.bound.target;
    const auto& publication=*model.bound.publication;
    check(view.instance(view.find({id,0}).value()).visible() && publication.nodeFlags(id)==sc::Object::unhoverable,
          "Independent visibility reset a second action or failed to reset drawing");
    cc::NodeRay ray{{1.5,0,3},{0,0,-12}};
    auto hit=[&]{return cc::interact(ray,scene,publication,view,library->meshes());};
    auto found=hit();
    check(found && found->object==id && found->distance==3 && !found->section,"Missed a mirrored line");
    ray.action=cc::NodeAction::Hover;
    check(!hit(),"An independent visibility rule erased inherited hover");
    ray.action=cc::NodeAction::Select;
    ray.origin={0,2,3};
    ray.radius=.25;
    ray.reach=2.74;
    check(!hit(),"A point projection exceeded interaction reach");
    ray.reach=2.75;
    found=hit();
    check(found && found->section==1 && found->distance==2.75 && found->point==glm::dvec3(0,2,.25),
          "Incorrect point tolerance or boundary distance");
    ray.origin={-4,0,0};
    ray.direction={1,0,0};
    found=hit();
    check(found && found->distance==1.75,"Parallel line hit missed the cap");
    ray.origin={1,0,0};
    found=hit();
    check(found && !found->distance,"A ray starting inside a capsule missed");
    ray.radius=-.1;
    reject([&]{(void)hit();});
    ray.radius=.25;
    ray.direction=glm::dvec3(0);
    reject([&]{(void)hit();});
    ray.direction={1,0,0};
    auto moved=it->transform;
    moved.local[3].x=16;
    scene.transform(scene.revision(),std::span(&moved,1));
    bool stale=false;
    try { (void)hit(); }
    catch (const std::logic_error&) { stale=true; }
    check(stale,"A ray used an outdated scene publication");
    model.bound.publish(scene);
    check(!cc::interact(ray,scene,*model.bound.publication,*model.bound.target,library->meshes()),
          "A republished marker kept its old bounds");
}

inline void nodeSwitches(bool animated) {
    namespace sc=cosmic::scene;
    Fixture fixture;
    const auto source=fixture.root/"Switches.glb";
    const auto [json,bytes]=switchDocument(animated);
    write(source,glb(json,bytes));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    auto doc=sc::Document::load(fixture.scene);
    sc::ObjectId front{},rear{};
    for (auto& row:doc.objects) if (row.mesh) {
        if (row.name=="Front") {
            front=row.transform.id;
            if (animated) row.scripts={170};
        } else rear=row.transform.id;
    }
    check(front && rear,"Node switches lost an authored mesh");
    auto verify=[&](cosmic::RenderScene& world,const sc::Publication& publication,const sc::Session& scene,uint8_t mask) {
        const auto visible=[&](auto object){return world.instance(world.find({object,0}).value()).visible();};
        check(visible(front)==!(mask&1) && visible(rear),"A switch lost an unrelated mesh or hid the wrong branch");
        check(publication.nodeFlags(front)==mask && publication.nodeFlags(rear)==sc::Object::unhoverable,
              "Visibility, selection and hover did not propagate independently");
        check(publication.lights().size()==((mask&1) ? 1u : 2u) &&
              publication.lightSlots().size()==publication.lights().size(),"Node visibility missed a mounted light");
        // When the front object is visually hidden it can still receive
        // either event. A disabled action continues through to the rear.
        cc::NodeRay ray{{0,0,3},{0,0,-2}};
        auto pick=[&]() {return cc::interact(ray,scene,publication,world,library->meshes());};
        const auto selected=pick();
        check(selected && selected->object==((mask&2) ? rear : front) &&
              selected->distance==((mask&2) ? 4 : 3),"Incorrect selection through a gated mesh");
        ray.action=cc::NodeAction::Hover;
        const auto hover=pick();
        check((mask&4) ? !hover : (hover && hover->object==front),"Hover followed the wrong switch");
        ray.reach=2;
        check(!pick(),"Out-of-range node interaction");
    };
    if (!animated) {
        sc::Session scene(doc);
        cc::ModelUpload upload;
        upload.build(library);
        upload.bound.publish(scene);
        verify(*upload.bound.target,*upload.bound.publication,scene,sc::Object::hidden);
        return;
    }
    const auto actor=cc::Character::fromLibrary(library);
    const std::array<sc::AssetId,1> scripts{170};
    check(actor && actor->rig().hasNodeFlags() && actor->rig().parameters().size()==4,
          "Missing animated node switches");
    auto exercise=[&](cc::CharacterScene& cast,const sc::Session& scene) {
        check(cast.controllers()==1 && cast.bindings().mounts().size()==1 &&
              cast.bindings().mounts().front().camera,"Visibility removed or disconnected the camera");
        verify(cast.target(),cast.bindings(),scene,sc::Object::hidden);
        cc::CharacterFrame state{front,170,0,0,0};
        auto seek=[&](uint64_t tick,uint8_t mask) {
            state.firstTick=tick;
            cast.sample(std::span(&state,1),120);
            verify(cast.target(),cast.bindings(),scene,mask);
            check(!cast.sample(std::span(&state,1),120),"Stable switch advanced a renderer revision");
        };
        seek(119,1);
        seek(120,2);
        seek(239,2);
        seek(240,5);
        seek(120,2);
        seek(0,1);
        state={front,170,0,120,0,0,0,.25f};
        cast.sample(std::span(&state,1),120);
        verify(cast.target(),cast.bindings(),scene,1);
        state.mix=.75f;
        cast.sample(std::span(&state,1),120);
        verify(cast.target(),cast.bindings(),scene,2);
    };
    const auto test=[&](const cc::Character& asset) {
        sc::Session scene(doc);
        cc::CharacterScene cast(asset,scene,scripts);
        check(actor->clipDigest(0)==asset.clipDigest(0),"Node channel identity changed on round trip");
        exercise(cast,scene);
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
    cc::CharacterScene cast(*motion,*selection,1,{});
    cast.publishWithControllers(scene,scripts);
    exercise(cast,scene);
    auto malformed=[&](std::string_view from,std::string_view to) {
        write(source,glb(change(json,from,to),bytes));
        reject([&]{(void)cc::createProject(source,fixture.root/"Invalid",fixture.options);});
    };
    malformed(R"("STEP")",R"("LINEAR")");
    malformed(R"("output":2)",R"("output":0)");
    malformed(R"("visible":false)",R"("visible":1)");
    malformed("/nodes/0/extensions/KHR_node_hoverability/hoverable",
              "/nodes/1/extensions/KHR_node_hoverability/hoverable");
    std::cout<<"Independent node switches passed editable, packed and indexed tests\n";
}

} // namespace character_test
