#include "SceneFixture.hpp"
#include <Scene/SceneFile.hpp>

#include <array>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace scene_test;
using Rule=ScriptRule;
using K=Rule::Kind;

constexpr Rule script{42};
constexpr Rule radius{42,1,K::Float,-100'000'000,100'000'000};
constexpr Rule oldRadius{42,1,K::Integer,0,0,1};
constexpr Rule link{42,3,K::Reference};
constexpr Rule oldLink{42,2,K::Reference,0,0,3};
constexpr Rule volume{42,5,K::Integer,INT32_MIN,INT32_MAX};
constexpr Rule oldVolume{42,4,K::Float,0,0,5};
constexpr Rule label{42,7,K::Text};
constexpr Rule oldLabel{42,6,K::Text,0,0,7};
constexpr std::array schema{script,radius,oldRadius,oldLink,link,oldVolume,volume,oldLabel,label};
constexpr std::array current{script,radius,link,volume,label};

Document sample(std::vector<ScriptField> fields={}) {
    Document d{2};
    d.objects.push_back({{1,0,pose(1)},"First",{},{},{},{42},ScriptFields(std::move(fields))});
    d.objects.push_back({{2,0,pose(2)},"Second"});
    return d;
}

const ScriptFields& read(const Session& scene, ObjectId id=1) {
    return scene.document().objects.at(scene.world().find(id).slot).scriptFields;
}

void unchanged(Session& scene, std::span<const Rule> rules) {
    const auto stamp=scene.revision();
    const auto selected=scene.selection();
    const auto state=scene.documentState();
    const auto history=scene.historyBytes();
    const auto before=scene.document().encode();
    const auto undo=scene.canUndo(), redo=scene.canRedo();
    const auto receipt=scene.scriptMigration();
    const auto components=scene.componentRevision();
    reject<std::invalid_argument>([&]{ scene.refreshScripts(stamp,rules); });
    check(scene.revision()==stamp && scene.selection()==selected && scene.documentState()==state &&
          scene.historyBytes()==history && scene.document().encode()==before &&
          scene.canUndo()==undo && scene.canRedo()==redo && scene.scriptMigration()==receipt &&
          scene.componentRevision()==components,"A failed migration changed the project");
}

void values() {
    auto legacy=sample({{42,1,-17},{42,2,ObjectReference{2}},{42,4,123.f},{42,6,std::string(500,'z')}});
    Session scene(legacy);
    auto stamp=scene.revision();
    const auto id=scene.documentState();
    const auto outline=scene.outlineRevision();
    unchanged(scene,current);
    scene.refreshScripts(stamp,schema);
    const ScriptFields expected({{42,1,-17.f},{42,3,ObjectReference{2}},{42,5,123},{42,7,std::string(500,'z')}});
    check(read(scene)==expected && scene.scriptMigration()==ScriptMigration{1,4,0,1} &&
          id!=scene.documentState() && scene.outlineRevision()==outline && !scene.canUndo(),
          "Missing migrated field or document identity");
    auto saved=scene.document().encode();
    check(Document::decode(saved).objects.at(0).scriptFields==expected,"New values were not saved");
    const auto clean=scene.documentState();
    reject([&]{ scene.refreshScripts(stamp,schema); });
    scene.refreshScripts(scene.revision(),schema);
    check(scene.documentState()==clean && scene.scriptMigration()==ScriptMigration{},"Second migration dirtied a scene");
    scene.erase(scene.revision(),scene.world().find(2));
    check(std::get<ObjectReference>(read(scene).all()[1].value).id==0,"Migrated link was not cleared");
    scene.undo(scene.revision());
    check(read(scene)==expected && scene.documentState()==clean,"Undo failed to restore a migrated reference");

    SceneLoad pending(scene,scene.revision());
    pending.prepare(legacy.encode(),schema);
    check(pending.document().objects.at(0).scriptFields==expected && scene.documentState()==clean,
          "Preparing a replacement modified the owner");
    pending.commit(scene);
    check(scene.scriptMigration().fields==4 && read(scene)==expected && !scene.canRedo() &&
          scene.documentState()!=clean,"Loading a scene lost the migration report");
    const auto after=scene.documentState();
    SceneLoad modern(scene,scene.revision());
    modern.prepare(saved,current);
    modern.commit(scene);
    check(scene.scriptMigration()==ScriptMigration{} && scene.documentState()!=after,"Load retained a stale receipt");
}

void constraints() {
    const auto refuse=[](std::vector<ScriptField> fields) {
        Session owner(sample(std::move(fields)));
        unchanged(owner,schema);
    };
    refuse({{42,1,16'777'217}});
    refuse({{42,4,1.25f}});
    refuse({{42,4,2147483648.f}});
    refuse({{42,4,-2147483904.f}});
    refuse({{42,1,16'777'216},{42,6,std::string("old")},{42,7,std::string("new")}});
    refuse({{42,2,ObjectReference{2}},{42,3,ObjectReference{2}}});
    refuse({{42,6,true}});
    refuse({{42,5,12.f}});
    const auto accept=[](ScriptField field,ScriptField expected) {
        Session owner(sample({field}));
        owner.refreshScripts(owner.revision(),schema);
        check(read(owner)==ScriptFields({expected}),"Rejected a lossless numeric boundary");
    };
    accept({42,1,-16'777'216},{42,1,-16'777'216.f});
    accept({42,1,67'108'864},{42,1,67'108'864.f});
    accept({42,4,-2147483648.f},{42,5,INT32_MIN});
    accept({42,4,2147483520.f},{42,5,2147483520});

    Session empty(sample());
    const auto bad=[&](std::initializer_list<Rule> rules){ unchanged(empty,rules); };
    bad({script,oldRadius});
    bad({script,radius,oldRadius,oldRadius});
    bad({script,radius,{42,1,K::Float,0,0,1}});
    bad({script,radius,{42,2,K::Text,0,0,1}});
    bad({script,radius,{42,2,K::Integer,0,0,1},{42,3,K::Integer,0,0,2}});
    bad({script,radius,{42,1,K::Integer,0,0,5},volume});
    bad({script,radius,{42,1,K::Integer,0,1,1}});
    bad({script,oldRadius,radius});
    bad({{42,0,K::Script,0,0,1},radius});
    bad({script,radius,{42,2,K::Reference,0,0,3},Rule{78},{78,3,K::Reference}});
    std::vector<Rule> many{script,radius};
    for (uint32_t i=2;i<=66;++i) many.push_back({42,i,K::Float,0,0,1});
    unchanged(empty,many);
    many.pop_back();
    empty.refreshScripts(empty.revision(),many);

    Session limits(sample({{42,1,6}}));
    unchanged(limits,std::array{script,Rule{42,1,K::Float,0,5},oldRadius});
    limits.refreshScripts(limits.revision(),schema);
    unchanged(limits,std::array{script,Rule{42,1,K::Float,0,5}});
}

void history() {
    Session scene(sample());
    auto first=[&] { return scene.world().find(1); };
    auto set=[&](int n) {
        scene.setScriptFields(scene.revision(),first(),42,
            std::array{ScriptField{42,1,n},ScriptField{42,2,ObjectReference{2}}});
    };
    const auto start=scene.documentState();
    scene.rename(scene.revision(),first(),"Changed");
    const auto renamed=scene.documentState();
    set(3);
    const auto originalId=scene.documentState();
    set(5);
    scene.setComponents(scene.revision(),first(),{},Camera{},{});
    const auto clone=scene.duplicate(scene.revision(),first());
    scene.erase(scene.revision(),scene.world().find(2));
    scene.setScripts(scene.revision(),first(),{});
    scene.erase(scene.revision(),scene.world().find(clone));
    const auto finalId=scene.documentState();
    for (int i=0;i<5;++i) scene.undo(scene.revision());
    check(scene.world().size()==2,"Unexpected undo cursor");
    scene.select(scene.revision(),first());
    const auto version=scene.revision();
    const auto old=scene.documentState();
    const auto bytes=scene.historyBytes();
    scene.refreshScripts(version,schema);
    const auto report=scene.scriptMigration();
    check(report.objects==1 && report.fields==2 && report.historyValues>0 && report.states==6 &&
          scene.canUndo() && scene.canRedo() && scene.documentState()!=old && scene.selection()==1 &&
          scene.historyBytes()==bytes,"Migration lost a save point, history or selection");
    const auto migrated=scene.documentState();
    const auto checkValues=[&](ObjectId id,float value, ObjectId target) {
        check(read(scene,id)==ScriptFields({{42,1,value},{42,3,ObjectReference{target}}}),
              "History restored a retired key");
    };
    checkValues(1,5,2);
    scene.undo(scene.revision());
    check(scene.documentState()!=originalId,"A previously saved incompatible state remained clean");
    checkValues(1,3,2);
    scene.undo(scene.revision());
    check(read(scene).empty() && scene.documentState()==renamed,"An unaffected save point was lost");
    scene.undo(scene.revision());
    check(scene.documentState()==start,"Unmodified initial state was dirtied");
    for (int i=0;i<3;++i) scene.redo(scene.revision());
    check(scene.documentState()==migrated,"A rewritten save point changed on redo");
    scene.redo(scene.revision());
    checkValues(1,5,2);
    scene.redo(scene.revision());
    checkValues(clone,5,2);
    scene.redo(scene.revision());
    checkValues(1,5,0);
    checkValues(clone,5,0);
    scene.redo(scene.revision());
    check(read(scene).empty(),"Removed script returned");
    scene.redo(scene.revision());
    check(!scene.canRedo() && scene.documentState()==finalId,"History-only values dirtied the active document");
    scene.refreshScripts(scene.revision(),current);
    check(scene.scriptMigration()==ScriptMigration{},"Schema change was not idempotent");
    scene.undo(scene.revision());
    checkValues(clone,5,0);
    const auto undo=scene.documentState();
    scene.rename(scene.revision(),first(),"Branched");
    check(!scene.canRedo() && scene.documentState()!=finalId && scene.documentState()!=undo,
          "Bifurcation reused a saved identity");
}

void staleHistory() {
    Session scene(sample({{42,1,10}}));
    const auto first=scene.world().find(1);
    scene.setScriptFields(scene.revision(),first,42,std::array{ScriptField{42,1,16'777'217}});
    scene.undo(scene.revision());
    unchanged(scene,schema);
    scene.redo(scene.revision());
    check(std::get<int32_t>(read(scene).all()[0].value)==16'777'217,"Failed migration modified redo");
    scene.erase(scene.revision(),first);
    unchanged(scene,schema);
    scene.undo(scene.revision());
    check(std::get<int32_t>(read(scene).all()[0].value)==16'777'217,"Failed migration modified a deleted object");
}

} // namespace

int main() try {
    values();
    constraints();
    history();
    staleHistory();
    std::cout << "Script migration, numeric boundaries, aliases, links, save points and retained history passed\n";
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
