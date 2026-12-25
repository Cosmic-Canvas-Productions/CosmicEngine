#include "AllocationProbe.hpp"
#include "SceneFixture.hpp"
#include <Scene/Session.hpp>
#include <Scene/Placement.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;

PrefabInfo identity() {
    return {{std::byte{1}}, {std::byte{2}}, "Rotor \"B\""};
}

Document branch() {
    Document doc{UINT64_MAX};
    doc.objects.push_back({{17,900,pose(0,0,9)},"Lamp",{},{},PointLight{}});
    doc.objects.push_back({{UINT64_MAX,0,pose(42)},"Dock"});
    doc.objects.push_back({{36,0,pose(57)},"Dock"});
    doc.objects.push_back({{900,UINT64_MAX,pose(0,2)},"Motor",Mesh{8,{32,33}},{},{},{80,9}});
    doc.objects.push_back({{4,17,pose(8)},"Eye",{},Camera{}});
    doc.objects[0].scripts={80};
    doc.objects[0].scriptFields=ScriptFields({
        {80,1,ObjectReference{900}}, {80,2,ObjectReference{36}},
        {80,3,ObjectReference{UINT64_MAX}}, {80,4,ObjectReference{17}}});
    doc.objects[3].scriptFields=ScriptFields({
        {80,1,ObjectReference{4}}, {80,2,ObjectReference{UINT64_MAX}},
        {80,3,ObjectReference{36}}, {80,4,ObjectReference{}},
        {9,1,int32_t(934)}, {9,2,std::string("Rotor\nphase")}, {9,3,false}, {9,4,glm::vec3(3,4,2)}});
    doc.physics=PhysicsSettings(physicsDefaults());
    return doc;
}

Prefab capture() {
    Session editor(branch());
    const auto rev=editor.revision();
    const auto saved=editor.document().encode();
    auto result=editor.capturePrefab(rev,editor.world().find(900),identity());
    check(editor.revision()==rev && !editor.canUndo() && editor.document().encode()==saved,"Capture edited the source");
    check(result.inputs().size()==2 && result.inputs()[0]=="Dock" && result.inputs()[1]=="Dock","Inputs merged by name");
    check(result.objects().size()==3 && result.objects()[0].transform.parent==0 &&
          result.objects()[0].transform.local==pose(0,2),"Invalid local root");
    return result;
}

using Kind=ScriptRule::Kind;
const std::vector<ScriptRule> schema{
    {9}, {9,1,Kind::Integer,0,0,11}, {9,2,Kind::Text}, {9,3,Kind::Boolean},
    {9,4,Kind::Vector3}, {9,11,Kind::Float,0,1000},
    {80}, {80,1,Kind::Reference}, {80,2,Kind::Reference}, {80,3,Kind::Reference}, {80,4,Kind::Reference}
};

Document destination() {
    Document doc{1000};
    doc.objects.push_back({{36,0,pose(70)},"Unrelated"});
    doc.objects.push_back({{5,0,pose(3)},"One"});
    doc.objects.push_back({{6,0,pose(4)},"Two"});
    return doc;
}

void roundTrip() {
    {
        auto source=branch();
        auto& camera=source.objects.back().camera.value();
        camera.projection={.0125f,450,0,1.6f};
        camera.output=CameraOutput::Primary;
        camera.priority=7;
        Session editor(source);
        const auto shot=editor.capturePrefab(editor.revision(),editor.world().find(900),identity());
        const auto data=shot.encode();
        check(data.contains(R"("cosmicPrefab": 3)") &&
              Prefab::decode(data).objects().back().camera==camera,"Prefab camera projection did not round-trip");
    }
    const auto encoded=capture().encode();
    check(encoded.find("physics")==std::string::npos && encoded.find("18446744073709551615")==std::string::npos,
          "Prefab retained scene-scoped state");
    const auto prefab=Prefab::decode(encoded);
    check(prefab.info()==identity() && prefab.encode()==encoded,"Unstable prefab round trip");
    Session scene(destination());
    const auto rev=scene.revision();
    const auto outline=scene.outlineRevision();
    const auto& graph=scene.world();
    const std::array a{graph.find(5),graph.find(6)}, b{graph.find(6),graph.find(5)};
    const std::array copies{PrefabPlacement{graph.find(36),a},PrefabPlacement{{},b,pose(100),"Another motor"}};
    const auto result=scene.instantiate(rev,prefab,copies,schema);
    check(result.first==1001 && result.count==2 && result.stride==3 &&
          result.migration==ScriptMigration{2,2,0,1},"Unexpected placement result");
    check(!scene.document().physics && scene.selection()==1001 && scene.document().lastId==1006 &&
          scene.world().size()==9,"Incomplete batch");
    Session::OutlineRange change;
    check(scene.outlineRange(outline,change) && change.first==3 && change.removed==0 && change.inserted==6,
          "No contiguous outline delta");
    auto verify=[&] {
        for (uint32_t i=0; i<2; ++i) {
            const auto first=1001+3*i;
            const auto& motor=scene.document().objects[3+3*i];
            const auto& lamp=scene.document().objects[4+3*i];
            const auto& eye=scene.document().objects[5+3*i];
            check(motor.name==(i?"Another motor":"Motor") && motor.mesh==Mesh{8,{32,33}} &&
                  lamp.light==PointLight{} && eye.camera==Camera{} && motor.scripts==std::vector<AssetId>{80,9},
                  "Lost name, mesh, light, camera or attachment");
            check(motor.transform.parent==(i?0u:36u) && lamp.transform.parent==first && eye.transform.parent==first+1 &&
                  scene.world().world(scene.world().find(first+2))==(i?pose(108,0,9):pose(78,2,9)),"Wrong hierarchy");
            auto link=[](const Object& obj,uint32_t offset) {
                return std::get<ObjectReference>(obj.scriptFields.forScript(80)[offset].value).id;
            };
            check(link(motor,0)==first+2 && link(motor,1)==5+i && link(motor,2)==6-i && !link(motor,3) &&
                  link(lamp,0)==first && link(lamp,1)==6-i && link(lamp,2)==5+i && link(lamp,3)==first+1,
                  "Incorrect link remap");
            const auto fields=motor.scriptFields.forScript(9);
            check(fields.size()==4 && fields[3].id==11 && std::get<float>(fields[3].value)==934 &&
                  std::get<std::string>(fields[0].value)=="Rotor\nphase" && !std::get<bool>(fields[1].value) &&
                  std::get<glm::vec3>(fields[2].value)==glm::vec3(3,4,2),"Saved fields changed");
        }
        check(scene.playSlots()==std::vector<uint32_t>{3,4,6,7},"Actor index lost an instance");
    };
    verify();
    const auto placed=scene.document().encode();
    check(Document::decode(placed).encode()==placed && prefab.encode()==encoded,"Source changed after schema migration");
    scene.undo(scene.revision());
    check(!scene.canUndo() && scene.canRedo() && scene.document().lastId==1006 &&
          scene.world().size()==3 && scene.playSlots().empty() && !scene.selection(),"Undo did not remove the whole batch");
    scene.redo(scene.revision());
    verify();
    check(scene.document().encode()==placed,"Redo changed the batch");
    scene.enterPlay(scene.revision());
    reject([&]{scene.capturePrefab(scene.revision(),scene.world().find(1001),identity());});
    reject([&]{scene.instantiate(scene.revision(),prefab,copies);});
    scene.leavePlay(scene.revision());
    verify();
    scene.erase(scene.revision(),scene.world().find(5));
    check(std::get<ObjectReference>(scene.document().objects[2].scriptFields.forScript(80)[1].value).id==0,
          "Deleting a bound input did not clear the reference");
    scene.undo(scene.revision());
    verify();
}

void referenceMapping() {
    ScriptFields data({{5,3,ObjectReference{}},{5,2,ObjectReference{8}},
        {5,1,std::string("A long string retained exactly")},{5,5,ObjectReference{UINT64_MAX}},
        {5,4,ObjectReference{8}},{5,6,false}});
    auto original=data;
    size_t calls{};
    auto unchanged=data.mapReferences([&](ObjectId id){++calls;return id;});
    check(calls==3 && unchanged.all().data()==data.all().data(),"Rebuilt unchanged references");
    reject([&]{(void)data.mapReferences([](ObjectId id)->ObjectId {
        if (id==UINT64_MAX) throw std::invalid_argument("Interrupted lookup");
        return 0;
    });});
    check(data==original,"A failing resolver mutated an existing field block");
    auto moved=data.mapReferences([&](ObjectId id) {
        data={}; // The returned result must hold its own snapshot.
        return id==8 ? ObjectId{} : ObjectId{71};
    });
    check(data.empty() && moved.all().size()==6 && moved.all().data()!=original.all().data(),
          "Reentrant lookup lost the original block");
    const auto target=[](const ScriptFields& values,size_t slot) {
        return std::get<ObjectReference>(values.all()[slot].value).id;
    };
    check(!target(moved,1) && !target(moved,2) && !target(moved,3) && target(moved,4)==71 &&
          target(original,1)==8 && target(original,4)==UINT64_MAX &&
          moved.all().front()==original.all().front() && moved.all().back()==original.all().back(),
          "Reference mapping damaged saved values");
}

void remappedAliases() {
    // Migrate a reference key, then bind different external targets on
    // each copy. Other keys must still refer to local members.
    auto rules=schema;
    auto& former=rules[rules.size()-3];
    check(former.script==80 && former.field==2,"Unexpected alias fixture");
    former.target=12;
    rules.push_back({80,12,Kind::Reference});
    auto prefab=capture();
    const auto original=prefab.encode();
    Session target(destination());
    const auto& world=target.world();
    std::array left{world.find(5),world.find(6)},right{world.find(6),world.find(5)};
    std::vector<PrefabPlacement> requests;
    for (size_t i=0;i<128;++i) requests.push_back({{},i%2 ? right : left});
    const auto result=target.instantiate(target.revision(),prefab,requests,rules);
    check(result.migration==ScriptMigration{256,384,0,1},"Wrong batch migration summary");
    const auto inspect=[&] {
        for (uint32_t i=0;i<128;++i) {
            const auto first=result.first+i*3;
            const auto link=[&](ObjectId id,uint32_t key) {
                const auto& obj=target.document().objects[target.world().find(id).slot];
                for (const auto& field:obj.scriptFields.forScript(80)) {
                    check(field.id!=2,"Old key survived migration");
                    if (field.id==key) return std::get<ObjectReference>(field.value).id;
                }
                throw std::runtime_error("Missing field");
            };
            check(link(first,1)==first+2 && link(first,12)==5+i%2 &&
                  link(first+1,12)==6-i%2 && link(first+1,1)==first,
                  "A migrated copy reused the wrong targets");
        }
    };
    inspect();
    target.undo(target.revision());
    target.redo(target.revision());
    inspect();
    check(prefab.encode()==original,"Migration rewrote the source asset");
}

void malformed() {
    const auto json=capture().encode();
    auto invalid=[&](std::string from,std::string to,bool all=false) {
        auto bad=json;
        auto at=bad.find(from);
        check(at!=std::string::npos,"Invalid negative test fixture");
        do {
            bad.replace(at,from.size(),to);
            at=bad.find(from,at+to.size());
        } while (all && at!=std::string::npos);
        reject([&]{(void)Prefab::decode(bad);});
    };
    invalid("\"cosmicPrefab\": 1","\"cosmicPrefab\": 9");
    invalid("\"cosmicPrefab\": 1","\"cosmicPrefab\": 1,\"cosmicPrefab\": 1");
    invalid("\"cosmicPrefab\": 1","\"cosmicPrefab\": 1,\"unknown\": false");
    invalid("\"project\": \"01","\"project\": \"00");
    invalid("\"id\": \"02","\"id\": \"00");
    invalid("\"id\": \"02","\"id\": \"ZZ");
    invalid("\"id\": \"02","\"id\": \"2");
    invalid("Rotor \\\"B\\\""," ");
    invalid("Rotor \\\"B\\\"","Text\\u0000");
    invalid("Rotor \\\"B\\\"",std::string(Prefab::maxNameBytes+1,'a'));
    invalid("\"inputs\": [","\"inputs\": null, \"extra\": [");
    invalid("\"id\": \"4\"","\"id\": \"5\"");
    invalid("\"id\": \"3\"","\"id\": \"2\"");
    invalid("\"parent\": \"0\"","\"parent\": \"1\"");
    invalid("\"parent\": \"1\"","\"parent\": \"0\"");
    invalid("\"parent\": \"1\"","\"parent\": \"3\"");
    invalid("\"value\": \"5\"","\"value\": \"6\"");
    invalid("\"value\": \"5\"","\"value\": \"4\"",true);
    invalid("\"value\": \"5\"","\"value\": \"18446744073709551615\"");
    invalid("\"script\": \"9\"","\"script\": \"99\"");
    invalid("\"id\": \"1\"","\"id\": \"01\"");
    for (size_t i=0; i<json.size(); i+=31) reject([&]{(void)Prefab::decode(std::string_view(json).substr(0,i));});
    reject([&]{(void)Prefab::decode(json+"{}");});
    reject([&]{(void)Document::decode(json);});
    reject([&]{(void)Prefab::decode(branch().encode());});
    Session source(branch());
    const auto root=source.world().find(900);
    auto info=identity();
    for (auto name : {std::string(""),std::string("\xc1\x81"),std::string(" Hub"),std::string("Hub\n")}) {
        info.name=name;
        reject([&]{(void)source.capturePrefab(source.revision(),root,info);});
    }
    source.select(source.revision(),root);
    reject([&]{(void)source.capturePrefab({},root,identity());});
    reject([&]{(void)source.capturePrefab(source.revision(),{},identity());});
}

struct Before {
    Revision revision;
    ObjectId selection;
    uint64_t outline,components,state;
    size_t history;
    bool undo,redo;
    std::string source;
    std::vector<uint32_t> actors;

    explicit Before(const Session& s)
        : revision(s.revision()), selection(s.selection()), outline(s.outlineRevision()),
          components(s.componentRevision()), state(s.documentState()), history(s.historyBytes()),
          undo(s.canUndo()), redo(s.canRedo()), source(s.document().encode()), actors(s.playSlots()) {}

    void verify(const Session& s) const {
        check(revision==s.revision() && selection==s.selection() && outline==s.outlineRevision() &&
              components==s.componentRevision() && state==s.documentState() && history==s.historyBytes() &&
              undo==s.canUndo() && redo==s.canRedo() && source==s.document().encode() && actors==s.playSlots(),
              "Rejected placement changed the document, runtime index or history");
    }
};

AssetCatalog catalog(bool complete) {
    std::vector<Asset> records{{AssetKind::Mesh,8,"Motor","motor",2},
                               {AssetKind::Material,32,"Blue","blue"}};
    if (complete) records.push_back({AssetKind::Material,33,"Red","red"});
    return AssetCatalog::fromEntries(std::move(records));
}

void rejection() {
    Session s(destination());
    Session foreign(destination());
    auto prefab=capture();
    const auto stale=s.revision();
    s.setCatalog(stale,catalog(false));
    const auto one=s.world().find(5),two=s.world().find(6);
    const std::array links{one,two};
    const std::array ok{PrefabPlacement{one,links}};
    const Before initial(s);
    reject([&]{s.instantiate(s.revision(),prefab,ok,schema);});
    initial.verify(s);
    s.setCatalog(s.revision(),catalog(true));
    s.select(s.revision(),two);
    s.rename(s.revision(),one,"Alternative name");
    s.undo(s.revision());
    const Before ready(s);
    auto place=[&](PrefabPlacement last) {
        std::array batch{ok[0],last};
        reject([&]{s.instantiate(s.revision(),prefab,batch,schema);});
        ready.verify(s);
    };
    const std::array missing{one,Entity{}},wrong{one,foreign.world().find(6)};
    place({one,missing});
    place({one,wrong});
    place({one,{}});
    place({one,std::span(links).first(1)});
    place({Entity{0,7},links});
    place({foreign.world().find(6),links});
    place({one,links,glm::mat4(0)});
    place({one,links,pose(std::numeric_limits<float>::infinity())});
    place({one,links,{},std::string_view("x\0y",3)});
    reject([&]{s.instantiate(stale,prefab,ok);});
    reject([&]{s.instantiate(s.revision(),prefab,{});});
    reject([&]{s.instantiate(s.revision(),prefab,ok,std::span<const ScriptRule>{});});
    auto bad=schema;
    bad[5].maximum=933;
    reject([&]{s.instantiate(s.revision(),prefab,ok,bad);});
    bad=schema;
    bad.back().kind=Kind::Vector3;
    reject([&]{s.instantiate(s.revision(),prefab,ok,bad);});
    ready.verify(s);
    s.redo(s.revision());
    check(s.document().objects[1].name=="Alternative name","Redo branch was destroyed");
    const auto first=s.instantiate(s.revision(),prefab,ok,schema);
    check(first.first==1001 && s.world().size()==6,"Failed placements consumed IDs");
    s.undo(s.revision());
    reject([&]{s.setCatalog(s.revision(),catalog(false));});
    reject([&]{s.instantiate(s.revision(),prefab,ok);}); // Superseded handles
    const std::array reused{s.world().find(5),s.world().find(5)};
    const std::array retry{PrefabPlacement{{},reused}};
    check(s.instantiate(s.revision(),prefab,retry,schema).first==1004 && !s.canRedo(),
          "Reused an ID after undo or retained a superseded history branch");

    Session small(destination(),32);
    reject<std::length_error>([&]{small.instantiate(small.revision(),prefab,ok);});
    auto ids=destination();
    ids.lastId=UINT64_MAX-2;
    Session exhausted(std::move(ids));
    reject<std::overflow_error>([&]{exhausted.instantiate(exhausted.revision(),prefab,ok);});
    check(exhausted.world().size()==3 && !exhausted.canUndo(),"Partial ID assignment");
}

void modelLighting() {
    const auto model=Prefab::fromModel(identity(),Document{},7);
    check(model.objects().size()==1 && !model.objects()[0].mesh && !model.objects()[0].light,
          "An image-only source needs a group, without a proxy or local light");
    reject([&]{(void)Prefab::fromModel(identity(),Document{});});
    reject([]{(void)EnvironmentSettings::imageBased(0);});
    const std::array copies{PrefabPlacement{}};
    Document initial{1};
    initial.objects.push_back({{1,0,pose(0)},"Camera",{},Camera{}});
    Session s(initial);
    const auto revision=s.revision();
    const auto added=s.instantiate(revision,model,copies,{},7);
    const auto expected=EnvironmentSettings::imageBased(7);
    check(added.first==2 && s.document().environment==expected && expected.sunLux==0 &&
          expected.skyLux==1 && expected.skyTint==glm::vec3(1) && expected.metering==MeterMode::Automatic &&
          Document::decode(s.document().encode()).environment==expected,"Model lost source lighting");
    reject([&]{(void)s.instantiate(revision,model,copies,{},8);});
    check(s.document().environment==expected && s.document().objects.size()==2,"Stale placement edited a sky");
    s.undo(s.revision());
    check(!s.document().environment && s.document().objects.size()==1 && !s.canUndo(),
          "Undo left a source environment behind");
    s.redo(s.revision());
    check(s.document().environment==expected && s.document().objects.size()==2,
          "Redo did not restore the model and its light together");
    s.instantiate(s.revision(),model,copies,{},8);
    check(s.document().environment==expected,"Another model silently replaced the environment");
    initial.environment.emplace().sunLux=14500;
    Session lit(initial);
    lit.instantiate(lit.revision(),model,copies,{},7);
    check(lit.document().environment==initial.environment,"Changed explicit lighting on an empty scene");
    initial.environment.reset();
    initial.objects[0].light.emplace();
    Session local(initial);
    local.instantiate(local.revision(),model,copies,{},7);
    check(!local.document().environment,"Model changed an illuminated scene");
}

void modelAssembly() {
    Document doc{5};
    doc.objects.push_back({{2,5,pose(0,8)},"A",Mesh{8,{32,33}}});
    doc.objects.push_back({{4,0,pose(5)},"B"});
    doc.objects.push_back({{3,5,pose(0,9)},"C",Mesh{8,{33,32}}});
    doc.objects.push_back({{1,4,pose(7)},"D"});
    doc.objects.push_back({{5,0,pose(0,0,1)},"E"});
    doc.objects[0].light=PointLight{{20,30,40},5,.01f,.25f,.6f,true};
    doc.objects[3].light.emplace().moving=true;
    const auto source=doc.encode();
    auto model=Prefab::fromModel(identity(),doc);
    const auto objects=model.objects();
    check(model.inputs().empty() && model.info()==identity() && objects.size()==6 &&
          objects[0].name==identity().name && objects[0].transform.local==pose(0) &&
          objects[1].name=="B" && objects[2].name=="E" && objects[3].name=="D" &&
          objects[4].name=="A" && objects[5].name=="C","Model assembly order");
    Session scene(Document{});
    scene.setCatalog(scene.revision(),catalog(true));
    auto encodedModel=model.encode();
    constexpr std::string_view header="\"cosmicPrefab\": 2";
    const auto tag=encodedModel.find(header);
    check(tag!=std::string::npos,"Missing light profile version");
    const auto saved=Prefab::decode(encodedModel);
    encodedModel[tag+header.size()-1]='1';
    reject([&]{(void)Prefab::decode(encodedModel);});
    std::array poses{PrefabPlacement{{},{},pose(17)},PrefabPlacement{}};
    const auto result=scene.instantiate(scene.revision(),saved,poses);
    const auto matrix=[&](ObjectId id){return scene.world().world(scene.world().find(id));};
    check(result.first==1 && scene.document().objects.size()==12 &&
          matrix(4)==pose(29) && matrix(5)==pose(17,8,1) && matrix(6)==pose(17,9,1) &&
          matrix(10)==pose(12) && matrix(11)==pose(0,8,1) && matrix(12)==pose(0,9,1) &&
          scene.document().objects[4].light==doc.objects[0].light &&
          scene.document().objects[9].light==doc.objects[3].light &&
          scene.document().objects[11].mesh->materials[0]==33 && source==doc.encode(),"Model placements");
    scene.undo(scene.revision());
    check(scene.document().objects.empty(),"Model placements require multiple undo commands");
    auto bad=[&](auto change) {
        auto input=doc;
        change(input);
        reject([&]{(void)Prefab::fromModel(identity(),std::move(input));});
    };
    bad([](auto& d){d={};});
    bad([](auto& d){++d.lastId;});
    bad([](auto& d){d.objects[0].transform.id=0;});
    bad([](auto& d){d.objects[0].transform.id=3;});
    bad([](auto& d){d.objects[0].transform.id=UINT64_MAX;});
    bad([](auto& d){d.objects[0].transform.parent=UINT64_MAX;});
    bad([](auto& d){d.objects[4].transform.parent=2;});
    bad([](auto& d){d.objects[1].transform.parent=4;});
    // A forest without any payload is invalid. Authored lights or
    // disabled cameras are independently useful model components.
    bad([](auto& d){for (auto& object:d.objects) {object.mesh.reset();object.light.reset();}});
    auto rig=doc;
    for (auto& object:rig.objects) object.mesh.reset();
    const auto lamps=Prefab::decode(Prefab::fromModel(identity(),rig).encode());
    check(lamps.objects().size()==6 && lamps.objects()[4].light==doc.objects[0].light &&
          lamps.objects()[3].light==doc.objects[3].light &&
          std::ranges::none_of(lamps.objects(),[](const auto& row){return bool(row.mesh);}),
          "Lost a light-only prefab or synthesized a mesh");
    for (auto& object:rig.objects) object.light.reset();
    rig.objects[0].camera.emplace().output=CameraOutput::Disabled;
    const auto camera=Prefab::decode(Prefab::fromModel(identity(),rig).encode());
    check(camera.objects()[4].camera==rig.objects[0].camera && camera.objects()[4].transform.parent==3,
          "Camera-only prefab lost its inactive camera or parent");
    bad([](auto& d){d.objects[0].light->radius=-.1f;});
    bad([](auto& d){d.objects[0].camera=Camera{};});
    bad([](auto& d){d.objects[0].scripts={1};});
    bad([](auto& d){d.objects[0].scriptFields=ScriptFields({{1,1,1.f}});});
    bad([](auto& d){d.physics=PhysicsSettings(physicsDefaults());});
    bad([](auto& d){d.objects[1].body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));});
    bad([](auto& d){d.objects[2].transform.local[2][3]=.25f;});
    reject([&]{(void)Prefab::fromModel({},doc);});

    // A forest built in reverse topological order also exercises the
    // iterative traversal with long parent chains.
    constexpr auto depth=32'768u;
    Document chain{depth};
    chain.objects.reserve(depth);
    for (uint32_t i=depth; i; --i) chain.objects.push_back({{i,i-1,pose(1)},"Joint"});
    chain.objects.front().mesh=Mesh{8,{32,33}};
    chain.objects.front().nodeFlags=Object::unhoverable;
    auto deep=Prefab::fromModel(identity(),std::move(chain));
    check(deep.objects().size()==depth+1 && deep.objects().back().mesh.has_value() &&
          deep.objects().back().transform.parent==depth,"Deep model changed links");
    check(Prefab::decode(deep.encode()).objects().back().nodeFlags==Object::unhoverable,
          "Large model lost the last node's authored flags");
}

void modelNodeState() {
    Document source{2};
    source.objects.push_back({{2,1},"Mesh",Mesh{8,{32,33}}});
    source.objects.push_back({{1,0},"Pivot"});
    source.objects[0].nodeFlags=Object::unselectable;
    source.objects[1].nodeFlags=Object::hidden|Object::unhoverable;
    const auto serialized=Prefab::fromModel(identity(),source).encode();
    const auto before=Prefab::decode(serialized);
    check(serialized.contains(R"("cosmicPrefab": 8)") && before.encode()==serialized &&
          !before.objects()[0].nodeFlags && before.objects()[1].nodeFlags==source.objects[1].nodeFlags &&
          before.objects()[2].nodeFlags==source.objects[0].nodeFlags,"Model flags moved to the wrong node");
    auto legacy=serialized;
    constexpr std::string_view version=R"("cosmicPrefab": 8)";
    legacy[legacy.find(version)+version.size()-1]='7';
    reject([&]{(void)Prefab::decode(legacy);});
    Session partial(Document{});
    const auto added=partial.instantiate(partial.revision(),before,std::array{PrefabPlacement{},PrefabPlacement{}});
    check(added.first==1 && added.stride==3 &&
          partial.capturePrefab(partial.revision(),partial.world().find(4),identity()).encode()==serialized,
          "Prefab placement or capture lost authored node flags");
    auto local=partial.document();
    // Independently customize selection on the pivot and visibility on
    // its child before updating the source model in both placements.
    local.objects[1].nodeFlags|=Object::unselectable;
    local.objects[2].nodeFlags|=Object::hidden;
    Session placed(local);
    source.objects[0].nodeFlags=0;
    source.objects[1].nodeFlags=Object::unhoverable;
    const auto after=Prefab::fromModel(identity(),source);
    const auto replace=[&](PrefabPolicy policy) {
        return placed.updatePrefabs(placed.revision(),before,after,std::array<ObjectId,2>{1,4},{},policy,{},{});
    };
    const auto preview=replace(PrefabPolicy::Preview);
    check(!preview.applied && !preview.conflicts && preview.objects==4 && placed.document().encode()==local.encode(),
          "Preview skipped an authored flag change or edited the document");
    const auto changed=replace(PrefabPolicy::Abort);
    const auto& rows=placed.document().objects;
    check(changed.applied && !changed.conflicts && changed.objects==4 &&
          rows[1].nodeFlags==(Object::unselectable|Object::unhoverable) && rows[2].nodeFlags==Object::hidden &&
          rows[4].nodeFlags==Object::unhoverable && !rows[5].nodeFlags,
          "Model update discarded a local flag override or leaked it across placements");
    const auto updated=placed.document().encode();
    const auto stamp=placed.revision();
    check(!replace(PrefabPolicy::Abort).objects && placed.revision()==stamp,"Repeated flag update added history");
    placed.undo(placed.revision());
    check(placed.document().encode()==local.encode(),"Flag-only model update lost its undo state");
    placed.redo(placed.revision());
    check(placed.document().encode()==updated,"Flag-only model update lost its redo state");
}

void restoreNodeData() {
    Document source{4};
    source.objects.push_back({{1,0},"Assembly"});
    source.objects.push_back({{2,1},"Rig"});
    source.objects.push_back({{3,2},"Lens",{},Camera{}});
    source.objects.push_back({{4,1},"Flag",Mesh{8,{32,33}}});
    source.objects[1].mount=ActorMount({9,0,pose(0),ActorNode::Kind::Controller});
    source.objects[2].mount=ActorMount({9,1,pose(2),ActorNode::Kind::Track});
    source.objects[2].nodeFlags=Object::unselectable;
    source.objects[3].nodeFlags=Object::hidden|Object::unhoverable;
    // The creation ABI has single-precision angles and no projector, doors,
    // tint or ramps. Restore the exact lamp even on a mixed mesh/light row.
    auto& lamp=source.objects[3].light.emplace();
    lamp.innerRadians=.08726646259971647;
    lamp.outerRadians=.3141592653589793;
    lamp.projectionMaterial=23;
    lamp.emission.controls.barnDoors=true;
    lamp.emission.controls.shadowColor={.25f,.5f,.75f};
    lamp.emission.controls.fogIntensity=.13f;
    lamp.emission.falloff.farEnabled=true;
    lamp.emission.falloff.farStart=4;
    lamp.emission.falloff.farEnd=7;
    auto& mesh=*source.objects[3].mesh;
    mesh.motion=MotionComponent(MeshMotion{});
    mesh.attributes=InstanceAttributes({{"_TAG",cosmic::attributes::ChannelScalar::UInt8,1,1,false,{183}}},
                                       InstancePose{pose(7),true});
    Session original(source);
    const auto prefab=original.capturePrefab(original.revision(),original.world().find(1),identity());
    check(cosmic::scene::detail::placementData(capture()).empty(),"Ordinary placement allocated extra data");
    const auto data=cosmic::scene::detail::placementData(prefab);
    std::vector<Creation> rows;
    std::vector<ObjectId> ids;
    for (const auto& member:prefab.objects()) {
        auto row=member;
        ids.push_back(row.transform.id);
        row.transform.id=0;
        row.mount={};
        row.nodeFlags=0;
        if (row.light) {
            row.light->innerRadians=float(row.light->innerRadians);
            row.light->outerRadians=float(row.light->outerRadians);
            row.light->emission.controls={};
            row.light->emission.falloff={};
            row.light->projectionMaterial=0;
        }
        if (row.mesh) {
            row.mesh->attributes={};
            row.mesh->motion={};
        }
        rows.push_back({std::move(row)});
    }
    Session recovered(Document{4});
    auto restore=[&](std::string_view input) {
        auto prepared=rows;
        cosmic::scene::detail::restorePlacementData(prepared,input);
        recovered.restoreObjects(recovered.revision(),std::move(prepared),ids);
    };
    auto failure=[&](std::string invalid) {
        const auto initial=recovered.revision();
        reject([&]{restore(invalid);});
        check(initial==recovered.revision() && !recovered.canUndo() && !recovered.world().size(),
              "Damaged placement published a partial restore");
    };
    failure(data.substr(0,data.size()/2));
    failure("[]");
    failure(R"([null,null,null,{"visible":0}])");
    failure(R"([null,null,null,{"scripts":["12"]}])");
    failure(R"([{"mesh":{"asset":"8"}},null,null,null])");
    auto mismatched=data;
    mismatched.replace(mismatched.find(R"("8")"),3,R"("7")");
    failure(mismatched);
    failure(R"([{"light":{}},null,null,null])");
    auto altered=data;
    constexpr std::string_view key=R"("innerRadians":)";
    const auto field=altered.find(key);
    check(field!=std::string::npos,"Missing native spotlight angles");
    const auto angle=field+key.size();
    altered.replace(angle,altered.find(',',angle)-angle,"0.0625");
    failure(altered);
    {
        const auto mixed=std::ranges::find_if(rows,[](const auto& row){return row.object.mesh && row.object.light;});
        check(mixed!=rows.end(),"Missing combined lamp and mesh row");
        const auto slot=static_cast<size_t>(mixed-rows.begin());
        auto parts=rows;
        parts[slot].object.mesh.reset();
        cosmic::scene::detail::restorePlacementData(parts,data,cosmic::scene::detail::PlacementPart::Light);
        check(parts[slot].object.light==lamp && !parts[slot].object.mesh && !parts[slot].object.nodeFlags,
              "Light restore lost precision or changed another component");
        parts=rows;
        parts[slot].object.light.reset();
        cosmic::scene::detail::restorePlacementData(parts,data,cosmic::scene::detail::PlacementPart::Mesh);
        check(!parts[slot].object.light && parts[slot].object.mesh->motion,
              "Mesh restore required or changed an unrelated lamp");
    }
    restore(data);
    auto checkResult=[&] {
        auto result=recovered.capturePrefab(recovered.revision(),recovered.world().find(1),identity());
        check(result.encode()==prefab.encode() && cosmic::scene::detail::placementData(result)==data,
              "Member restore changed flags, actor links or instance data");
    };
    checkResult();
    recovered.undo(recovered.revision());
    check(!recovered.world().size(),"Restoration required more than one undo");
    recovered.redo(recovered.revision());
    checkResult();
}

void bodies() {
    auto original=branch();
    auto& owner=original.objects[3];
    owner.transform.parent=0;
    owner.body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));
    Session s(std::move(original));
    auto prefab=Prefab::decode(s.capturePrefab(s.revision(),s.world().find(900),identity()).encode());
    Session target(destination());
    const std::array inputs{target.world().find(5),target.world().find(6)};
    const auto host=target.world().find(36);
    std::array placement{PrefabPlacement{{},inputs,pose(4)},PrefabPlacement{host,inputs}};
    const Before empty(target);
    reject([&]{target.instantiate(target.revision(),prefab,placement);});
    placement[1].parent={};
    placement[1].local=glm::scale(pose(9),glm::vec3(3));
    reject([&]{target.instantiate(target.revision(),prefab,placement);});
    empty.verify(target);
    placement[1].local=pose(9);
    auto result=target.instantiate(target.revision(),prefab,placement);
    check(!result.migration.fields && result.count==2 && target.bodyCount()==2 &&
          target.document().objects[6].body==s.document().objects[3].body,"Lost rigid bodies");
    target.undo(target.revision());
    check(!target.bodyCount(),"Undo kept a body");
    target.redo(target.revision());
    check(target.bodyCount()==2,"Redo lost a body");
}

size_t allocationFaults(bool growth) {
    auto prefab=capture();
    Session target(destination());
    target.rename(target.revision(),target.world().find(36),"Alternate timeline");
    target.undo(target.revision());
    const Before initial(target);
    const std::array links{target.world().find(5),target.world().find(6)};
    const std::vector copies(growth?22:2,PrefabPlacement{{},links,pose(3),"Motor from the prefab library"});
    for (size_t step=0; step<2048; ++step) {
        try {
            failAfter=step;
            target.instantiate(target.revision(),prefab,copies,schema);
            failAfter=SIZE_MAX;
        } catch (const std::bad_alloc&) {
            failAfter=SIZE_MAX;
            initial.verify(target);
            continue;
        }
        check(step>0 && target.document().objects.size()==3+3*copies.size() &&
              !target.canRedo() && target.selection()==1001,"Unable to recover from failed allocations");
        return step;
    }
    throw std::runtime_error("Placement did not recover");
}

void scale() {
    // Capture a deep chain whose leaf comes first in the scene file.
    constexpr uint32_t depth=32'768;
    Document tall{depth};
    tall.objects.reserve(depth);
    for (uint32_t i=depth; i; --i) tall.objects.push_back({{i,i-1,pose(0,1)},"Part"});
    tall.objects.front().scripts={10};
    tall.objects.front().scriptFields=ScriptFields({{10,1,ObjectReference{1}}});
    tall.objects.back().scripts={10};
    tall.objects.back().scriptFields=ScriptFields({{10,1,ObjectReference{depth}}});
    Session source(std::move(tall));
    const auto json=source.capturePrefab(source.revision(),source.world().find(1),identity()).encode();
    auto prefab=Prefab::decode(json);
    check(prefab.encode()==json && prefab.inputs().empty(),"Deep branch changed in storage");
    Session target(destination());
    const std::array poses{PrefabPlacement{target.world().find(5)},PrefabPlacement{{},{},pose(6)}};
    const auto result=target.instantiate(target.revision(),prefab,poses);
    const auto last=result.first+depth*2-1;
    check(target.world().world(target.world().find(last))==pose(6,float(depth-1)) &&
          target.world().world(target.world().find(last-depth))==pose(3,float(depth)) &&
          std::get<ObjectReference>(target.document().objects.back().scriptFields.all()[0].value).id==last-depth+1 &&
          std::get<ObjectReference>(target.document().objects[3].scriptFields.all()[0].value).id==last-depth,
          "Deep placement lost an internal reference or transform");
    target.undo(target.revision());
    check(target.world().size()==3,"Deep undo failed");
    target.redo(target.revision());
    check(target.world().size()==3+depth*2,"Deep redo failed");

    // A small branch in a large scene should not allocate an ID table
    // proportional to the surrounding document.
    allocations.store(0);
    bytes.store(0);
    watching=true;
    auto leaf=target.capturePrefab(target.revision(),target.world().find(last),identity());
    watching=false;
    const auto used=bytes.load();
    check(leaf.storageBytes()>=sizeof(Prefab)+sizeof(Object)+sizeof(std::string)+sizeof(AssetId)+sizeof(ScriptField) &&
          leaf.storageBytes()<65536 && prefab.storageBytes()>=depth*sizeof(Object) &&
          prefab.storageBytes()>leaf.storageBytes(),"Incorrect retained prefab charge");
    check(leaf.inputs().size()==1 && leaf.objects().size()==1 && used<64*1024,
          "Sparse capture allocated a full-scene copy");
    std::cout << "Leaf capture in " << target.world().size() << " objects used " << allocations.load()
              << " allocations and " << used << " bytes\n";
}

void limits() {
    Document doc{1};
    doc.objects.push_back({{1,0,pose(4)},"Panel",Mesh{15,std::vector<AssetId>(65'536,22)}});
    Session catalog(std::move(doc));
    const auto panel=catalog.capturePrefab(catalog.revision(),catalog.world().find(1),identity());
    check(panel.storageBytes()>=sizeof(Prefab)+sizeof(Object)+65'536*sizeof(AssetId),
          "Prefab charge omitted material storage");
    Session target(destination());
    const Before before(target);
    const std::vector<PrefabPlacement> many(4096);
    // Expanding the material lists eagerly would allocate 2 GiB. Check the
    // reservation before any copies or destination poses are created.
    bytes.store(0);
    watching=true;
    reject<std::length_error>([&]{target.instantiate(target.revision(),panel,many);});
    watching=false;
    check(bytes.load()<65536,"Rejected placement allocated the batch");
    before.verify(target);
    const auto root=target.capturePrefab(target.revision(),target.world().find(36),identity());
    Session nearEnd(Document{UINT64_MAX-1});
    const std::array last{PrefabPlacement{}};
    check(nearEnd.instantiate(nearEnd.revision(),root,last).first==UINT64_MAX &&
          nearEnd.world().id(nearEnd.world().at(0))==UINT64_MAX,"Failed the last representable ID");
    nearEnd.undo(nearEnd.revision());
    reject<std::overflow_error>([&]{nearEnd.instantiate(nearEnd.revision(),root,last);});
    check(nearEnd.canRedo(),"Exhaustion broke redo");

    Document full{Document::maxObjects-1};
    full.objects.reserve(full.lastId);
    for (ObjectId i=1;i<=full.lastId;++i) full.objects.push_back({{i,0,pose(2)},""});
    Session scene(std::move(full));
    reject<std::length_error>([&]{scene.instantiate(scene.revision(),root,many);});
    const auto final=scene.instantiate(scene.revision(),root,last);
    check(final.first==Document::maxObjects && scene.world().size()==Document::maxObjects,"Incorrect capacity boundary");
    reject<std::length_error>([&]{scene.instantiate(scene.revision(),root,last);});
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    check(scene.world().size()==Document::maxObjects,"History at document limit");
}

void varied() {
    // IDs and physical rows deliberately disagree. Compare by source name
    // to avoid depending on the order in which siblings were visited.
    std::mt19937 rng(4711);
    uint64_t checked{};
    for (uint32_t trial=0; trial<64; ++trial) {
        const auto n=2+rng()%191;
        Document doc{UINT64_MAX};
        const auto id=[](uint32_t i) {return UINT64_MAX-7919*uint64_t(i);};
        const auto name=[](uint32_t i) {return std::to_string(i);};
        auto outside=n+3;
        for (uint32_t i=n; i<outside; ++i) doc.objects.push_back({{id(i),0,pose(7)},name(i)});
        std::vector<uint32_t> parents(n);
        std::vector<std::array<uint32_t,7>> refs(n);
        for (uint32_t i=0; i<n; ++i) {
            parents[i]=i?rng()%i:outside-1;
            Object item{{id(i),id(parents[i]),pose(1)},name(i)};
            item.scripts={1};
            std::vector<ScriptField> fields;
            for (uint32_t f=0; f<refs[i].size(); ++f) {
                const auto to=rng()%(outside+1);
                refs[i][f]=to;
                fields.push_back({1,f+1,ObjectReference{to==outside?0:id(to)}});
            }
            item.scriptFields=ScriptFields(std::move(fields));
            doc.objects.push_back(std::move(item));
        }
        std::shuffle(doc.objects.begin(),doc.objects.end(),rng);
        Session source(std::move(doc));
        const auto prefab=Prefab::decode(source.capturePrefab(source.revision(),source.world().find(id(0)),identity()).encode());
        Document known{3};
        for (uint32_t i=n; i<outside; ++i) known.objects.push_back({{1+i-n,0,pose(2)},name(i)});
        Session target(std::move(known));
        std::vector<Entity> bindings;
        for (const auto& label : prefab.inputs()) bindings.push_back(target.world().find(std::stoul(label)+1-n));
        const std::array entries{PrefabPlacement{{},bindings},PrefabPlacement{target.world().find(2),bindings}};
        target.instantiate(target.revision(),prefab,entries);
        const auto& graph=target.world();
        for (uint32_t i=0; i<2; ++i) {
            for (uint32_t j=0; j<n; ++j) {
                auto from=3+i*n+j;
                const auto& object=target.document().objects[from];
                const auto k=std::stoul(object.name);
                auto verify=[&](ObjectId actual,uint32_t expected) {
                    const auto e=graph.find(actual);
                    check(e && target.document().objects[e.slot].name==name(expected),
                          "Random branch remapped to wrong target");
                    if (expected<n) check(e.slot>=3+i*n && e.slot<3+(i+1)*n,"Link crossed instance boundary");
                    ++checked;
                };
                if (k) verify(object.transform.parent,parents[k]);
                else check(object.transform.parent==(i?2u:0u),"Unexpected root");
                const auto fields=object.scriptFields.all();
                for (uint32_t f=0; f<fields.size(); ++f) {
                    auto link=std::get<ObjectReference>(fields[f].value).id;
                    if (refs[k][f]==outside) check(!link,"Null value changed");
                    else verify(link,refs[k][f]);
                }
            }
        }
        const auto geometry=target.document().encode();
        target.undo(target.revision());
        target.redo(target.revision());
        check(target.document().encode()==geometry,"Random redo diverged");
    }
    std::cout << "Checked " << checked << " parent and script links across 64 shuffled forests\n";
}

} // namespace

int main() {
    try {
        roundTrip();
        referenceMapping();
        remappedAliases();
        malformed();
        rejection();
        modelAssembly();
        modelLighting();
        modelNodeState();
        restoreNodeData();
        bodies();
        auto faults=allocationFaults(false)+allocationFaults(true);
        scale();
        limits();
        varied();
        std::cout << "Recovered " << faults << " failed allocations during placement\n";
        std::cout << "Prefab round trip, placements and migration passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
