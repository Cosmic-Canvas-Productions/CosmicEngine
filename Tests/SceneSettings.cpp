#include "SceneFixture.hpp"
#include <Scene/SceneFile.hpp>

#include <iostream>
#include <limits>
#include <string>

namespace {
using namespace scene_test;

Document read(std::string_view block, unsigned version=4) {
    return Document::decode(std::string(R"({"cosmicScene":)")+std::to_string(version)+
        R"(,"lastId":"0","physics":)"+std::string(block)+R"(,"objects":[]})");
}

void files() {
    const PhysicsSettings defaults(physicsDefaults());
    auto plain = Document{}.encode();
    std::erase(plain,' ');
    check(plain.contains(R"("cosmicScene":1)") && !plain.contains("physics"),"Implicit defaults changed legacy files");
    auto empty=read("{}");
    check(empty.physics==defaults && Document::decode(empty.encode()).physics==defaults,"Lost ownership of defaults");
    auto special = physicsDefaults();
    special.gravity={1.25f,0,-0.000125f};
    special.workers=4;
    special.steps=8;
    special.maxPairs=87654;
    special.maxConstraints=2049;
    special.maxEvents=512;
    special.scratchBytes=12345678;
    special.maxCommands=8000;
    const auto source = read(R"({"gravity":[1.25,0,-0.000125],"workers":4,"substeps":8,"maxPairs":87654,)"
                             R"("maxConstraints":2049,"maxContactEvents":512,"scratchBytes":12345678,"maxCommands":8000})");
    const auto encoded=source.encode();
    check(source.physics==PhysicsSettings(special) && Document::decode(encoded).encode()==encoded,
          "Configuration round trip failed");
    for (unsigned v=1; v<4; ++v) reject<std::exception>([&]{ (void)read("{}",v); });
    for (const char* json : {
        "null", "false", "0", "[]", R"({"extra":1})", R"({"workers":1,"workers":2})",
        R"({"gravity":null})", R"({"gravity":"0"})", R"({"gravity":[1,2]})",
        R"({"gravity":[1,2,3,4]})", R"({"gravity":[1,false,3]})", R"({"gravity":[-10001,0,0]})",
        R"({"workers":-1})", R"({"workers":1.0})", R"({"workers":0})", R"({"workers":17})",
        R"({"workers":4294967297})", R"({"substeps":null})", R"({"substeps":0})", R"({"substeps":9})",
        R"({"maxPairs":63})", R"({"maxPairs":1048577})", R"({"maxConstraints":63})",
        R"({"maxConstraints":262145})", R"({"maxContactEvents":0})", R"({"maxContactEvents":1048577})",
        R"({"scratchBytes":1023})", R"({"scratchBytes":536870913})", R"({"maxCommands":0})",
        R"({"maxCommands":524289})"
    }) reject<std::exception>([&]{ (void)read(json); });
    special.gravity.y=std::numeric_limits<float>::quiet_NaN();
    reject<std::invalid_argument>([&]{ (void)PhysicsSettings(special); });
    special.gravity.y=-std::numeric_limits<float>::infinity();
    reject<std::invalid_argument>([&]{ (void)PhysicsSettings(special); });
    (void)read(R"({"gravity":[10000,-10000,0],"workers":16,"substeps":8,"maxPairs":1048576,)"
               R"("maxConstraints":262144,"maxContactEvents":1048576,"scratchBytes":536870912,"maxCommands":524288})");
    (void)read(R"({"maxPairs":64,"maxConstraints":64,"maxContactEvents":1,"scratchBytes":1024,"maxCommands":1})");
}

void edits() {
    const auto value=read(R"({"gravity":[0,-1.62,0],"substeps":2})").physics;
    Session live(example());
    live.select(live.revision(),live.world().find(2));
    const auto saved=live.documentState();
    const auto initial=live.revision();
    const auto components=live.componentRevision();
    const auto outline=live.outlineRevision();
    live.setPhysics(initial,std::nullopt);
    check(live.revision()==initial && !live.canUndo(),"Clearing absent settings created history");
    live.setPhysics(initial,value);
    const auto committed=live.revision();
    const auto dirty=live.documentState();
    const auto cost=live.historyBytes();
    reject([&]{live.setPhysics(initial,{});});
    live.setPhysics(committed,value);
    check(live.revision()==committed && dirty!=saved && cost && cost==live.historyBytes() &&
          live.document().physics==value && live.selection()==2 && live.componentRevision()==components &&
          live.outlineRevision()==outline,"Unexpected settings edit effects");
    live.undo(live.revision());
    check(!live.document().physics && live.canRedo() && live.documentState()==saved,"Undo settings");
    live.redo(live.revision());
    check(live.document().physics==value && live.documentState()==dirty,"Redo settings");
    live.setPhysics(live.revision(),{});
    check(!live.document().physics && !live.document().encode().contains("physics"),"Remove settings");
    live.undo(live.revision());
    live.enterPlay(live.revision());
    reject([&]{live.setPhysics(live.revision(),{});});
    SceneCopy inPlay(live);
    check(inPlay.append(live) && Document::decode(inPlay.encode()).physics==value && !live.snapshot().physics,
          "Authored copy or render snapshot kept the wrong settings");
    live.leavePlay(live.revision());
    check(live.document().physics==value && live.canRedo(),"Play changed settings or history");
    live.setPhysics(live.revision(),PhysicsSettings(physicsDefaults()));
    check(!live.canRedo() && live.document().physics!=value,"History branch retained abandoned settings");
    Session tiny({},1);
    reject<std::length_error>([&]{tiny.setPhysics(tiny.revision(),value);});
    check(!tiny.document().physics && !tiny.canUndo() && tiny.historyBytes()==0,"Over-budget settings retained");
    Session blank(Document{});
    blank.setPhysics(blank.revision(),value);
    SceneCopy noObjects(blank);
    check(noObjects.complete() && Document::decode(noObjects.encode()).physics==value,"Empty scene dropped settings");
}

void paging() {
    auto doc=read(R"({"gravity":[0,-0.00001,0],"workers":4,"substeps":7,"maxPairs":2048})");
    doc.lastId=4099;
    for (ObjectId i=1;i<=doc.lastId;++i) doc.objects.push_back({{i,0,pose(float(i))},"Crate"});
    doc.objects[3000].body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));
    const auto encoded=doc.encode();
    auto again=Document::decode(encoded);
    check(again.physics==doc.physics && again.encode()==encoded && again.objects[3000].body,
          "Large document omitted settings");
    Session live(std::move(again));
    SceneCopy complete(live);
    while (!complete.append(live)) {}
    SceneCopy interrupted(live);
    check(!interrupted.append(live),"Scene copy finished too early");
    live.setPhysics(live.revision(),{});
    reject([&]{(void)interrupted.append(live);});
    reject([&]{(void)interrupted.encode();});
    check(complete.encode()==encoded,"Completed copy changed with owner");
    SceneLoad restore(live,live.revision());
    restore.prepare(complete.encode(),std::nullopt);
    check(!live.document().physics && restore.document().physics==doc.physics,"Preparation changed active settings");
    restore.commit(live);
    check(live.document().physics==doc.physics && live.bodyCount()==1 && !live.canUndo(),"Lost settings during load");
    SceneLoad bad(live,live.revision());
    reject<std::exception>([&]{bad.prepare(R"({"cosmicScene":4,"lastId":"0","physics":null,"objects":[]})",std::nullopt);});
    check(live.document().physics==doc.physics && live.bodyCount()==1,"Bad settings replaced valid scene");
}
} // namespace

int main() {
    try {
        files();
        edits();
        paging();
        std::cout << "Scene physics settings, legacy files, ownership, paging, play, edits and history passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
