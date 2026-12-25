#include "SceneFixture.hpp"
#include <Core/BodyRules.hpp>
#include <Scene/SceneFile.hpp>
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;

const auto sphere = bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0});
const auto floorShape = bodyDefaults(COSMIC_STATIC,COSMIC_BOX,{5,.1f,5});

Document roots(uint32_t count) {
    Document doc{count};
    doc.objects.reserve(count);
    for (uint32_t i=0;i<count;++i) doc.objects.push_back({{i+1,0,pose(0)}});
    return doc;
}

void roundTrip() {
    Document scene = roots(3);
    scene.objects[0].body = BodyComponent(floorShape);
    auto parked = bodyDefaults(COSMIC_KINEMATIC,COSMIC_CAPSULE,{.4f,1.3f,0});
    parked.flags = COSMIC_START_SUSPENDED;
    scene.objects[1].body = BodyComponent(parked);
    auto full = sphere;
    full.mass = 4;
    full.friction = 10;
    full.restitution = .87f;
    full.linearDamping = 0;
    full.angularDamping = .8f;
    full.linear = {-1.25f,2.1e-8f,3};
    full.angular = {5,0,2};
    full.gravityFactor = -.4f;
    full.flags = COSMIC_NO_SLEEP | COSMIC_CONTINUOUS;
    full.layer = 7;
    full.mask = 192;
    auto& owner=scene.objects[2];
    owner.body = BodyComponent(full);
    owner.transform.local = glm::rotate(pose(99990,-543,40),1.25f,glm::normalize(glm::vec3(3,4,7)));
    owner.scripts = {33};
    owner.scriptFields=ScriptFields({{33,1,ObjectReference{2}}});
    const auto json=scene.encode();
    const auto again=Document::decode(json);
    check(json.contains("\"body\"") && json.contains("\"capsule\"") &&
          json.contains("\"startSuspended\"") && again.encode()==json,
          "Body document did not round-trip");
    for (size_t i=0;i<scene.objects.size();++i)
        check(scene.objects[i].body==again.objects[i].body,"Lost body settings");
    check(again.objects.back().scriptFields==owner.scriptFields,"Lost script fields");
    // A particle emitter selects a newer scene format without changing the body schema.
    owner.particles=ParticleComponent(ParticleState{});
    const auto mixed=scene.encode();
    const auto restored=Document::decode(mixed);
    check(mixed.contains(R"("cosmicScene": 8)") && restored.objects.back().body==owner.body &&
          restored.objects.back().particles==owner.particles,"Body and emitter failed to round-trip together");
    owner.particles={};
    for (auto& obj : scene.objects) obj.body={};
    const auto version2=scene.encode();
    check(!version2.contains("\"body\"") && Document::decode(version2).encode()==version2,"Legacy encoding changed");

    auto large=roots(4099);
    large.objects.back().body=BodyComponent(full);
    large.objects[1].body=BodyComponent(floorShape);
    auto packed=large.encode();
    check(packed.starts_with(R"({"cosmicScene":3,)") &&
          Document::decode(packed).objects.back().body==large.objects.back().body,"Large scene lost physics");
    auto flags=sphere;
    flags.flags=COSMIC_SENSOR | COSMIC_LOCK_ROTATION;
    flags.mask=0;
    large.objects[4095].body=BodyComponent(flags);
    Session live(std::move(large));
    SceneCopy saved(live);
    while (!saved.complete()) saved.append(live);
    SceneCopy partial(live);
    check(!partial.append(live),"Scene copy was not paged");
    const auto target=live.world().find(4096);
    live.setBodies(live.revision(),std::array{BodyEdit{target,{}}});
    reject([&]{ partial.append(live); });
    check(live.bodyCount()==2,"Lost body count");
    SceneLoad restore(live,live.revision());
    restore.prepare(saved.encode(),std::nullopt);
    restore.commit(live);
    check(live.bodyCount()==3 && live.document().objects[4095].body==BodyComponent(flags) &&
          !live.world().contains(target) && !live.canUndo(),"Replacement kept the old body index or history");
}

void advanced() {
    Document source=roots(5);
    source.objects[0].name="Dock";
    source.objects[0].body=BodyComponent(floorShape);
    source.objects[1].name="Hatch";
    source.objects[2].name="Scaled visual";
    source.objects[2].transform.parent=2;
    source.objects[2].transform.local=glm::scale(pose(1),glm::vec3(3,.25f,2));
    {
        const CosmicQuaternion identity{0,0,0,1};
        CosmicColliderPart parts[]{
            {COSMIC_BOX,{1,.3f,2},{1,0,0},identity,0,0},
            {COSMIC_CAPSULE,{.1f,.4f,0},{.5f,.5f,0},{0,0,.70710678f,.70710678f},0,0},
            {COSMIC_CONVEX_HULL,{},{-1,0,1},identity,4,0}};
        CosmicVector3 vertices[]{{0,0,0},{1,0,0},{0,1,0},{0,0,1}};
        CosmicJoint hinge{1,COSMIC_HINGE,0,{-1,0,0},{0,1,0},-.3f,1.1f,.5f,0};
        CosmicBodyGeometry data{parts,vertices,nullptr,&hinge,3,4,0,1};
        auto body=bodyDefaults(COSMIC_DYNAMIC,COSMIC_COMPOUND,{});
        body.geometry=&data;
        source.objects[1].body=BodyComponent(body);
        uint32_t indices[]{0,2,1,0,1,3};
        parts[0]={COSMIC_TRIANGLE_MESH,{},{},identity,4,6};
        data={parts,vertices,indices,nullptr,1,4,6,0};
        body=bodyDefaults(COSMIC_STATIC,COSMIC_TRIANGLE_MESH,{});
        body.geometry=&data;
        source.objects[3].body=BodyComponent(body);
        vertices[0].x=100;
        indices[0]=100;
        hinge.other=0;
    }
    const auto json=source.encode();
    check(json.contains(R"("cosmicScene": 7)") && json.contains("triangleMesh") &&
          json.contains("convexHull") && json.contains("hinge"),"New body schema missing");
    auto loaded=Document::decode(json);
    check(loaded.encode()==json && loaded.objects[1].body==source.objects[1].body &&
          loaded.objects[3].body==source.objects[3].body,"Immutable geometry data changed on round trip");
    auto invalid=[&](std::string from,std::string to) {
        auto malformed=json;
        malformed.replace(malformed.find(from),from.size(),to);
        reject<std::exception>([&]{ (void)Document::decode(malformed); });
    };
    invalid(R"("cosmicScene": 7)",R"("cosmicScene": 6)");
    invalid(R"("other": "1")",R"("other": "2")");
    invalid(R"("other": "1")",R"("other": "5")");
    invalid(R"("other": "1")",R"("other": "50")");
    invalid(R"("type": "hinge")",R"("type": "fixed")");
    invalid(R"("type": "convexHull")",R"("type": "triangleMesh")");
    Session scene(std::move(loaded));
    const auto find=[&](ObjectId id){return scene.world().find(id);};
    const auto linked=[&](ObjectId id,ObjectId target) {
        const auto joints=scene.document().objects[find(id).slot].body.joints();
        return joints.size()==1 && joints[0].other==target;
    };
    auto initial=scene.revision();
    reject([&]{scene.erase(initial,find(1));});
    reject([&]{scene.setBodies(initial,std::array{BodyEdit{find(1),{}}});});
    check(initial==scene.revision() && !scene.canUndo(),"Broken link changed the document");
    scene.setBodies(initial,std::array{BodyEdit{find(1),{}},BodyEdit{find(2),BodyComponent(sphere)}});
    scene.undo(scene.revision());
    check(linked(2,1) && scene.bodyCount()==3,"Undo failed to restore a pair of linked bodies");
    auto copies=scene.editBranches(scene.revision(),std::array{find(2),find(1)},true);
    check(linked(copies[0],copies[1]),"Duplicating a linked selection retained a stale joint target");
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    check(linked(copies[0],copies[1]),"History lost the copied joint link");
    auto prefab=scene.capturePrefab(scene.revision(),find(2),{{std::byte{1}},{std::byte{2}},"Hatch"});
    auto bytes=prefab.encode();
    check(bytes.contains(R"("cosmicPrefab": 4)") && prefab.inputs().size()==1,"Prefab lost the external joint input");
    const auto asset=Prefab::decode(bytes);
    const auto target=std::array{find(4)};
    const std::array place{PrefabPlacement{{},target,pose(10)}};
    const auto copy=scene.instantiate(scene.revision(),asset,place);
    check(linked(copy.first,4),"Prefab joint was not rebound to its chosen input");
    const auto none=std::array{find(5)};
    reject([&]{scene.instantiate(scene.revision(),asset,std::array{PrefabPlacement{{},none}});});
    scene.editBranches(scene.revision(),std::array{find(4),find(copy.first)},false);
    scene.undo(scene.revision());
    check(linked(copy.first,4),"Undoing a linked erase lost its joint");
}

void invalidData() {
    auto parse=[](std::string value,uint32_t version=3) {
        return Document::decode("{\"cosmicScene\":"+std::to_string(version)+
            R"(,"lastId":"8","objects":[{"id":"8","parent":"0","name":"Root","local":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],"body":)"+
            value+"}]}");
    };
    const std::string part=R"({"motion":"dynamic","collider":{"type":"sphere","radius":0.25})";
    auto normal=parse(part+"}");
    const auto expanded=parse(part+R"(,"layer":31,"mask":4294967295,"sensor":true,"continuous":true})",7);
    const auto* gate=expanded.objects[0].body.get();
    check(gate && gate->layer==31 && gate->mask==UINT32_MAX && gate->flags==(COSMIC_SENSOR|COSMIC_CONTINUOUS),
          "Version 7 lost high layers or swept sensors");
    reject<std::exception>([&]{ parse(part+R"(,"layer":32})",7); });
    reject<std::exception>([&]{ parse(part+R"(,"mask":4294967296})",7); });
    check(normal.objects[0].body==BodyComponent(sphere),"Incorrect body defaults");
    for (auto version : {4u,5u,6u,7u,8u})
        check(parse(part+"}",version).objects[0].body==BodyComponent(sphere),"Later versions changed body defaults");
    for (auto version : {1u,2u,UINT32_MAX}) reject<std::exception>([&]{ parse(part+"}",version); });
    for (auto key : {R"("sensor":1)",R"("sensor":true,"continuous":true)",R"("motion":"static")",
                     R"("friction":null)",R"("layer":8)",R"("mask":-1)",R"("mask":1.5)",R"("mask":256)",
                     R"("mass":0)",R"("mass":1e9)",R"("linearVelocity":[999,999,0])",R"("angularVelocity":[0,0])",
                     R"("angularVelocity":[0,0,-1e-26],"lockRotation":true)",
                     R"("linearVelocity":[600,1e-26,800])",R"("angularVelocity":[0,200,0.01])",
                     R"("angularVelocity":[0,1,0],"lockRotation":true)",R"("restitution":1.01)",R"("gravityFactor":101)",
                     R"("sensor":false,"sensor":false)",R"("unknown":0)"})
        reject<std::exception>([&]{ parse(part+","+key+"}"); });
    for (auto bad : {"null","{}",R"({"motion":"static"})",R"({"motion":"dynamic","collider":null})",
                     R"({"motion":"static","collider":{"type":"box","halfExtents":[1,0,1]}})",
                     R"({"motion":"dynamic","collider":{"type":"capsule","radius":1}})",
                     R"({"motion":"static","collider":{"type":"sphere","radius":0.1,"halfExtents":[1,1,1]}})",
                     R"({"motion":"kinematic","collider":{"type":"sphere","radius":1},"linearVelocity":[0,1,0]})",
                     R"({"motion":"kinematic","collider":{"type":"sphere","radius":1},"linearVelocity":[1e-26,0,0]})",
                     R"({"motion":"static","collider":{"type":"sphere","radius":1},"angularVelocity":[0,-1e-29,0]})",
                     R"({"motion":"static","collider":{"type":"sphere","radius":1},"continuous":true})",
                     R"({"motion":"dynamic","collider":{"type":"cone","radius":1}})"})
        reject<std::exception>([&]{ parse(bad); });
    auto invalid=[](auto mutate) {
        auto body=sphere;
        mutate(body);
        reject<std::invalid_argument>([&]{ (void)BodyComponent(body); });
    };
    invalid([](auto& b){ b.flags=32; });
    invalid([](auto& b){ b.flags=COSMIC_START_SUSPENDED; b.linear.y=1; });
    invalid([](auto& b){ b.flags=COSMIC_START_SUSPENDED; b.angular.x=.00001f; });
    invalid([](auto& b){ b.shape=0; });
    invalid([](auto& b){ b.size.y=1; });
    invalid([](auto& b){ b.linear.z=std::numeric_limits<float>::infinity(); });
    invalid([](auto& b){ b.friction=std::numeric_limits<float>::quiet_NaN(); });
    invalid([](auto& b){ b.motion=3; });
    invalid([](auto& b){ b.flags=COSMIC_LOCK_ROTATION; b.angular.y=std::numeric_limits<float>::denorm_min(); });
    invalid([](auto& b){ b.motion=COSMIC_STATIC; b.mass=0; b.linear.z=-1e-26f; });
    for (auto v : {CosmicVector3{0,800,600},CosmicVector3{-600,0,800},CosmicVector3{-800,600,-0.f}}) {
        auto body=sphere;
        body.linear=v;
        body.angular={120,160,0};
        (void)BodyComponent(body);
    }
    auto fixed=floorShape;
    fixed.mass=-0.f;
    fixed.linear={-0.f,0.f,-0.f};
    (void)BodyComponent(fixed);
}

void edits() {
    Session scene(roots(4));
    auto find=[&](ObjectId id){ return scene.world().find(id); };
    auto count=[&](uint32_t expected) {
        uint32_t actual{};
        for (const auto& obj : scene.document().objects) if (obj.body) ++actual;
        check(actual==expected && scene.bodyCount()==expected,"Stale authored body count");
    };
    const BodyComponent ball(sphere), slab(floorShape);
    const auto a=find(1), b=find(2), d=find(4);
    const auto before=scene.outlineRevision();
    const auto batch=std::array{BodyEdit{b,slab},BodyEdit{a,ball}};
    const auto stale=scene.revision();
    scene.setBodies(stale,batch);
    count(2);
    std::array<Session::OutlineRange,4> patch;
    const auto changed=scene.outlinePatch(before,patch);
    check(changed && *changed==1 && patch[0].first==0 && patch[0].removed==2 && patch[0].inserted==2,
          "Body metadata did not reach the outline");
    const auto after=scene.revision();
    const auto retained=scene.historyBytes();
    reject([&]{ scene.setBodies(stale,batch); });
    scene.setBodies(after,batch);
    reject([&]{ scene.setBodies(after,std::array{BodyEdit{a,{}},BodyEdit{a,ball}}); });
    reject([&]{ scene.setBodies(after,std::array{BodyEdit{a,{}},BodyEdit{{},ball}}); });
    check(scene.revision()==after && scene.historyBytes()==retained,"No-op or failed command changed history");
    scene.undo(after); count(0);
    scene.redo(scene.revision()); count(2);
    scene.setComponents(scene.revision(),a,{},Camera{},PointLight{});
    count(2);
    check(scene.document().objects[0].body==ball,"Camera edit replaced a physics component");
    scene.transform(scene.revision(),std::array{Transform{4,3,pose(2)}});
    const auto locked=scene.revision();
    reject([&]{ scene.setBodies(locked,std::array{BodyEdit{a,{}},BodyEdit{d,ball}}); });
    reject([&]{ scene.transform(locked,std::array{Transform{2,0,pose(3)},Transform{1,3,pose(3)}}); });
    for (float scale : {-1.f,0.f,.99f,1.002f,2.f})
        reject([&]{ scene.transform(locked,std::array{Transform{1,0,glm::scale(pose(0),glm::vec3(scale,1,1))}}); });
    auto shear=pose(0);
    shear[1].x=.3f;
    reject([&]{ scene.transform(locked,std::array{Transform{1,0,shear}}); });
    reject([&]{ scene.transform(locked,std::array{Transform{1,0,pose(100001)}}); });
    check(scene.revision()==locked && scene.world().local(b)==pose(0),"Invalid rigid transform partially committed");
    count(2);
    scene.enterPlay(locked);
    reject([&]{ scene.setBodies(scene.revision(),batch); });
    scene.leavePlay(scene.revision());
    count(2);
    const auto duplicate=scene.duplicate(scene.revision(),find(1));
    count(3);
    reject([&]{ scene.setBodies(scene.revision(),batch); });
    scene.setBodies(scene.revision(),std::array{BodyEdit{find(1),{}}}); count(2);
    check(scene.document().objects[find(duplicate).slot].body==ball,"Editing source mutated copy");
    scene.erase(scene.revision(),find(duplicate)); count(1);
    scene.undo(scene.revision()); count(2);
    scene.undo(scene.revision()); count(3);
    scene.undo(scene.revision()); count(2);
    Object object;
    object.body=ball;
    auto id=scene.create(scene.revision(),object);
    count(3);
    scene.undo(scene.revision()); count(2);
    scene.redo(scene.revision()); count(3);
    check(scene.document().objects[find(id).slot].body==ball,"Body not restored on redo");
    object.transform.parent=1;
    reject([&]{ scene.create(scene.revision(),object); });
    count(3);
    Session tiny(roots(1),32);
    reject<std::length_error>([&]{ tiny.setBodies(tiny.revision(),std::array{BodyEdit{tiny.world().find(1),ball}}); });
    check(!tiny.canUndo() && tiny.bodyCount()==0,"Over-budget body retained");
}

void playMembership() {
    constexpr uint32_t count=2057;
    const BodyComponent ball(sphere);
    auto inspect=[](const Session& scene) {
        const auto& objects=scene.document().objects;
        std::vector<uint32_t> expected;
        for (uint32_t i=0;i<objects.size();++i)
            if (objects[i].body || !objects[i].scripts.empty()) expected.push_back(i);
        std::ranges::sort(expected,{},[&](uint32_t i){return objects[i].transform.id;});
        check(expected==scene.playSlots(),"Indexed play rows differ from script and body owners");
    };
    for (uint32_t stride : {1u,11u,64u,65u,129u,1024u}) {
        auto source=roots(count);
        for (uint32_t i=0;i<count;++i) {
            auto& object=source.objects[i];
            if (i%stride==0) object.scripts.push_back(1);
            if (i%83==0) object.body=ball;
            else if (i && i%5==1) object.transform.parent=1;
        }
        // Keep the visual group member eligible even if it has a script.
        std::mt19937 order(467+stride);
        std::ranges::shuffle(source.objects,order);
        Session scene(std::move(source));
        auto get=[&](ObjectId id){return scene.world().find(id);};
        auto undo=[&]{ scene.undo(scene.revision()); inspect(scene); };
        auto redo=[&]{ scene.redo(scene.revision()); inspect(scene); };
        inspect(scene);
        scene.setScripts(scene.revision(),get(1),{});
        inspect(scene);
        scene.setBodies(scene.revision(),std::array{BodyEdit{get(1),{}}});
        inspect(scene);
        undo();
        undo();
        redo();
        redo();
        scene.erase(scene.revision(),get(1));
        inspect(scene);
        undo();
        redo();
        undo();
        scene.group(scene.revision(),std::array{get(3)},"Rigid group",{},ball);
        inspect(scene);
        undo();
        redo();
        undo();
        scene.duplicate(scene.revision(),get(1));
        inspect(scene);
        undo();
        redo();
        scene.enterPlay(scene.revision());
        inspect(scene);
        scene.leavePlay(scene.revision());
        auto other=roots(126);
        other.objects[63].scripts.push_back(11);
        other.objects[64].body=ball;
        const auto file=other.encode();
        SceneLoad load(scene,scene.revision());
        load.prepare(file,std::nullopt);
        load.commit(scene);
        inspect(scene);
    }
}

void limits() {
    constexpr auto max=cosmic::body::maxCount;
    auto doc=roots(max+1);
    const BodyComponent ball(sphere);
    for (auto& obj : doc.objects) obj.body=ball;
    reject<std::exception>([&]{ (void)doc.compile(); });
    doc.objects[0].body={};
    Session owner(std::move(doc));
    const auto first=owner.world().find(1), last=owner.world().find(max+1);
    auto initial=owner.revision();
    reject<std::length_error>([&]{ (void)owner.duplicate(initial,last); });
    reject<std::length_error>([&]{ owner.setBodies(initial,std::array{BodyEdit{first,ball}}); });
    check(owner.revision()==initial && owner.bodyCount()==max && !owner.canUndo(),"Overflow changed state");
    owner.setBodies(initial,std::array{BodyEdit{first,ball},BodyEdit{last,{}}});
    check(owner.bodyCount()==max && owner.document().objects.front().body==ball,"Cannot move body at capacity");
    owner.undo(owner.revision());
    check(owner.bodyCount()==max && !owner.document().objects.front().body,"Body count on undo at capacity");
}
}

int main() {
    try {
        roundTrip();
        advanced();
        invalidData();
        edits();
        playMembership();
        limits();
        std::cout << "Body schema, compatibility, grouped changes, root invariants, copy, history and 65536-body limit passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
