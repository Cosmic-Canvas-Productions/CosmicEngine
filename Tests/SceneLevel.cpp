#include "SceneFixture.hpp"
#include "AllocationProbe.hpp"
#include <Scene/Level.hpp>
#include <Scene/SceneFile.hpp>

#include <array>
#include <barrier>
#include <future>
#include <iostream>
#include <numeric>
#include <stop_token>
#include <string>

namespace {
using namespace scene_test;

using Kind=ScriptRule::Kind;
constexpr std::array rules{
    ScriptRule{401,0,Kind::Script},
    ScriptRule{401,1,Kind::Reference},
    ScriptRule{401,2,Kind::Text},
    ScriptRule{401,3,Kind::Integer,0,0,4},
    ScriptRule{401,4,Kind::Float,-50,50},
    ScriptRule{402,0,Kind::Script}
};

Document destination() {
    Document doc{17};
    doc.objects.push_back({{1,3,pose(2)},"Shade",Mesh{UINT64_MAX,{301}}});
    doc.objects.push_back({{2,0,pose(6)},"Camera",{},Camera{1.f},{},{402}});
    auto sphere=bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0});
    sphere.flags=COSMIC_START_SUSPENDED;
    doc.objects.push_back({{3,0,pose(3)},"Lamp",{},{},{},{401},
        ScriptFields({{401,1,ObjectReference{1}},{401,2,std::string(80,'a')},{401,3,int32_t(9)}}),
        BodyComponent(sphere)});
    return doc;
}

void attach(Session& owner) {
    owner.setCatalog(owner.revision(),AssetCatalog::fromEntries({
        {AssetKind::Mesh,UINT64_MAX,"Box","box",1},
        {AssetKind::Material,301,"Copper","copper"},
        {AssetKind::Material,302,"Tin","tin"}}));
}

auto request(const LevelLoad& load,uint32_t capacity=4) {
    return std::array{PlayReserve{load.candidate().world().find(3),capacity}};
}

void initialLevels() {
    using Origin=LevelLoad::Origin;
    Session editor(example());
    attach(editor);
    editor.rename(editor.revision(),editor.world().find(4),"Renamed");
    editor.select(editor.revision(),editor.world().find(2));
    const auto history=editor.historyBytes();
    const auto version=editor.documentState();
    const auto source=editor.document().encode();
    const auto stamp=editor.revision();
    auto level=destination();
    level.environment.emplace().skyLux=1800;
    const auto encoded=level.encode();
    LevelLoad start(editor,stamp,{},Origin::Editing),other(editor,stamp,{},Origin::Editing);
    reject([&]{ start.commitStart(editor); });
    reject([&]{ LevelLoad invalid(editor,stamp,{},static_cast<Origin>(2)); });
    start.prepare(encoded,rules);
    other.prepare(encoded,rules);
    start.prime(request(start));
    other.prime();
    check(start.matches(editor) && other.matches(editor) && editor.revision()==stamp,
          "Preparation edited the source");
    start.commitStart(editor);
    check(start.world().document().environment==level.environment &&
          start.world().snapshot().environment==level.environment && !editor.document().environment,
          "Reserved level population lost its lighting or changed the editor");
    check(!start.matches(editor) && !other.matches(editor) && editor.revision()!=stamp &&
          version==editor.documentState() && editor.historyBytes()==history && editor.document().encode()==source,
          "Initial entry reused a token or changed the document");
    reject([&]{ other.commitStart(editor); });
    reject([&]{ start.commitStart(editor); });
    start.world().leavePlay(start.world().revision());
    editor.enterPlay(editor.revision());
    reject([&]{ LevelLoad invalid(editor,editor.revision(),{},Origin::Editing); });
    LevelLoad replacement(editor,editor.revision());
    replacement.prepare(encoded,rules);
    replacement.prime();
    reject([&]{ replacement.commitStart(editor); });
    editor.leavePlay(editor.revision());
    editor.undo(editor.revision());
    check(editor.canRedo(),"Initial entry invalidated undo");
    std::cout << "Direct level startup retained edits and rejected competing requests\n";
}

void phases() {
    Session owner(example()), other(example());
    attach(owner);
    owner.rename(owner.revision(),owner.world().find(4),"Renamed");
    owner.select(owner.revision(),owner.world().find(2));
    const auto source=owner.document().encode();
    const auto identity=owner.documentState();
    const auto history=owner.historyBytes();
    reject([&]{ LevelLoad invalid(owner,owner.revision()); });
    owner.enterPlay(owner.revision());
    other.enterPlay(other.revision());
    const auto stamp=owner.revision();
    const auto original=owner.world().find(1);
    const auto encoded=destination().encode();
    reject([&]{ LevelLoad stale(owner,other.revision()); });
    LevelLoad load(owner,stamp);
    reject([&]{ (void)load.world(); });
    reject([&]{ (void)load.cost(); });
    reject([&]{ load.prime(); });
    load.prepare(encoded,rules);
    reject([&]{ load.prepare(encoded,rules); });
    check(!load.matches(owner) && load.candidate().shareCatalog()==owner.shareCatalog(),
          "Unprimed world or catalog mismatch");
    check(load.candidate().scriptMigration().fields==1 && !load.candidate().playing(),"Missing script migration");
    const auto& fields=load.candidate().document().objects[2].scriptFields.all();
    check(fields.size()==3 && fields[2].id==4 && std::get<float>(fields[2].value)==9,"Migration changed value");
    reject([&]{ load.prime(std::array{PlayReserve{original,4}}); });
    const auto plan=request(load);
    load.prime(plan);
    reject([&]{ load.prime(plan); });
    reject([&]{ (void)load.candidate(); });
    const auto& cost=load.cost();
    auto& scene=load.world();
    const auto& graph=scene.world();
    check(cost.authored==3 && cost.objects==9 && cost.bodies==4 && cost.instances==4 &&
          cost.graphPeak>=cost.graphBytes && cost.graphBytes && cost.indexBytes && cost.reserveBytes &&
          cost.inputBytes==encoded.size() && cost.documentBytes>=3*sizeof(Object) && cost.parserPeak,
          "Level costs do not include the population");
    check(scene.playing() && graph.size()==9 && load.matches(owner) && !load.matches(other) &&
          graph.world(graph.find(1))==pose(5) && !scene.visible(graph.find(19)) &&
          !graph.contains(original) && graph.parent(graph.find(19))==graph.find(18),
          "Incorrect world or lifetime");
    const auto& clone=scene.document().objects[graph.find(18).slot];
    check(std::get<ObjectReference>(clone.scriptFields.all()[0].value).id==19,"Stale link in clone");
    owner.simulate(std::array{TransformEdit{original,pose(11)}});
    check(owner.revision()==stamp && load.matches(owner) && graph.world(graph.find(1))==pose(5),
          "Current simulation interfered with a candidate");
    Session::RetiredWorld old;
    const auto before=allocations.load();
    watching=true;
    owner.leavePlay(stamp,&old);
    watching=false;
    check(allocations==before && !old.empty() && !load.matches(owner),"Retirement allocated or reused a level");
    check(owner.documentState()==identity && owner.historyBytes()==history && owner.selection()==2 &&
          owner.document().encode()==source && owner.canUndo(),"Level changed the editable document");
    owner.enterPlay(owner.revision());
    check(!load.matches(owner),"Prepared world survived playing twice");
    reject([&] { owner.leavePlay(owner.revision(),&old); });
    check(owner.playing(),"An occupied retirement released a world");
    owner.leavePlay(owner.revision());
    owner.undo(owner.revision());
    check(owner.document().objects[0].name=="First","Undo after a level");
    owner.redo(owner.revision());
    check(owner.document().encode()==source,"Redo after a level");
    other.leavePlay(other.revision());
    std::cout << "Checked asset sharing, old IDs, script migration, suspended copies, selection and undo\n";
}

LevelCost prepare(Session& owner,std::string_view input,const LevelLimits& limits,uint32_t count=4) {
    LevelLoad candidate(owner,owner.revision(),limits);
    candidate.prepare(input,rules);
    candidate.prime(request(candidate,count));
    return candidate.cost();
}

void budgets() {
    Session owner(example());
    attach(owner);
    owner.enterPlay(owner.revision());
    const auto target=owner.revision();
    const auto text=destination().encode();
    const auto cost=prepare(owner,text,{});
    LevelLimits exact{cost.inputBytes,cost.parserPeak,cost.documentBytes,cost.graphPeak,cost.reserveBytes,cost.objects};
    check(prepare(owner,text,exact).graphPeak==cost.graphPeak,"An exact budget did not pass");
    for (auto bound : {&LevelLimits::inputBytes,&LevelLimits::parserBytes,&LevelLimits::documentBytes,
                       &LevelLimits::graphBytes,&LevelLimits::reserveBytes}) {
        auto limit=exact;
        --(limit.*bound);
        if (bound==&LevelLimits::graphBytes || bound==&LevelLimits::parserBytes)
            reject<std::bad_alloc>([&]{ (void)prepare(owner,text,limit); });
        else reject([&]{ (void)prepare(owner,text,limit); });
        check(owner.revision()==target && owner.playing(),"A budget rejection changed the current world");
    }
    for (auto size : {0u,2u,8u,uint32_t(Document::maxObjects+1)}) {
        auto limit=exact;
        limit.objects=size;
        reject([&]{ (void)prepare(owner,text,limit); });
    }
    auto invalid=destination();
    invalid.objects[0].mesh->asset=99;
    reject([&]{ (void)prepare(owner,invalid.encode(),{}); });
    reject([&]{ LevelLoad id(owner,target); id.prepare(text,{}); });
    reject([&]{ LevelLoad id(owner,target); id.prepare(text+"{}",rules); });
    std::stop_source cancel;
    cancel.request_stop();
    LevelLoad interrupted(owner,target);
    reject<std::runtime_error>([&]{ interrupted.prepare(text,rules,cancel.get_token()); });
    LevelLoad pending(owner,target);
    pending.prepare(text,rules);
    reject<std::runtime_error>([&]{ pending.prime(request(pending),cancel.get_token()); });
    check(!pending.matches(owner) && owner.playing(),"Cancelled request published a world");
    std::cout << "Exact byte limits passed, every smaller limit rejected. Input " << cost.inputBytes
              << ", parser " << cost.parserPeak << ", document " << cost.documentBytes << ", graph "
              << cost.graphPeak << ", reserve " << cost.reserveBytes << ", indices " << cost.indexBytes << '\n';
    owner.leavePlay(target);
}

void allocationsAndLifetime() {
    // The prepared and retired graphs may outlive the session and the
    // worker. ASan checks that both still have their original allocators.
    const auto text=destination().encode();
    std::unique_ptr<LevelLoad> later;
    Session::RetiredWorld storage;
    {
        Session owner(example());
        attach(owner);
        owner.enterPlay(owner.revision());
        const auto stamp=owner.revision();
        size_t faults{};
        for (;faults<512;++faults) {
            failAfter=faults;
            try {
                (void)prepare(owner,text,{});
                failAfter=SIZE_MAX;
                break;
            } catch (const std::bad_alloc&) {
                failAfter=SIZE_MAX;
            }
            check(owner.playing() && owner.revision()==stamp && owner.world().size()==5,
                  "A failed loader disturbed the active game");
        }
        check(faults>8 && faults<512,"Level preparation never recovered");
        std::cout << "Recovered after " << faults << " successive allocation failures\n";
        later=std::make_unique<LevelLoad>(owner,stamp);
        owner.leavePlay(stamp);
    }
    later->prepare(text,rules);
    later->prime(request(*later));
    auto& next=later->world();
    check(next.catalog() && next.world().size()==9,"Captured provider did not outlive the source");
    const auto start=allocations.load();
    watching=true;
    next.leavePlay(next.revision(),&storage);
    watching=false;
    check(allocations==start && !storage.empty(),"Retiring a pooled level allocated");
    reject([&]{ (void)later->world(); });
    later.reset();
}

void boundaries() {
    Session owner(example());
    attach(owner);
    owner.enterPlay(owner.revision());
    auto text=destination().encode();
    const auto name=text.find("Shade");
    check(name<text.size(),"Missing encoded name");
    text.replace(name,5,"\\u03a9");
    for (size_t split=0;split<=6;++split) {
        const auto encoded=std::string(256*1024-name-split,' ')+text;
        const auto immutable=encoded;
        LevelLoad first(owner,owner.revision());
        first.prepare(encoded,rules);
        check(encoded==immutable && first.candidate().document().objects[0].name=="\xce\xa9",
              "Split Unicode escape or input ownership");
        first.prime();
        const auto data=first.cost();
        auto exact=LevelLimits{};
        exact.parserBytes=data.parserPeak;
        LevelLoad next(owner,owner.revision(),exact);
        next.prepare(encoded,rules);
        next.prime();
        check(next.cost().parserPeak==data.parserPeak,"Variable parser budget");
        --exact.parserBytes;
        reject<std::bad_alloc>([&]{ (void)prepare(owner,encoded,exact); });
        reject([&]{ (void)prepare(owner,encoded+"x",{}); });
    }
    // A complete first window followed by more whitespace is still one
    // JSON document. Unconsumed data after that window must be rejected.
    text.resize(3*256*1024+1,' ');
    (void)prepare(owner,text,{});
    text.back()='[';
    reject([&]{ (void)prepare(owner,text,{}); });
    owner.leavePlay(owner.revision());
}

void transientLevels() {
    Session editor(example());
    attach(editor);
    editor.enterPlay(editor.revision());
    auto source=destination().encode();
    for (uint32_t count : {0u,1u,4u}) {
        LevelLoad stage(editor,editor.revision());
        stage.prepare(source,rules);
        const auto old=stage.candidate().world().find(2);
        const auto token=stage.candidate().revision();
        const auto initial=stage.candidate().document().encode();
        if (count) stage.prime(request(stage,count));
        else stage.prime();
        auto& current=stage.world();
        const auto live=current.revision();
        auto& graph=current.world();
        auto camera=graph.find(2);
        auto root=graph.find(3);
        check(live.generation!=token.generation && camera && !graph.contains(old) &&
              current.playSlots().size()==(count>1 ? count+1 : 2) &&
              current.playInstances().size()==count && current.visible(root)==(count==0) &&
              graph.world(graph.find(1))==pose(5),"Inconsistent level generation, reserve or visible state");
        SceneCopy copy(current);
        check(copy.append(current) && copy.encode()==initial,"Level scene copy lost authored values");
        const auto activeSlots=current.playSlots();
        auto bytesBefore=allocations.load();
        watching=true;
        for (int i=0;i<256;++i) {
            current.simulate(std::array{TransformEdit{camera,pose(float(i))}});
            check(graph.world(camera)==pose(float(i)) && graph.world(graph.find(1))==pose(5),
                  "Level graph or scratch reuse");
        }
        watching=false;
        check(allocations==bytesBefore && activeSlots==current.playSlots(),"Unexpected allocation or changed binding map");
        auto snapshot=current.snapshot();
        check(snapshot.objects.size()==graph.size() && snapshot.objects[camera.slot].transform.local==pose(255),
              "Incorrect transient snapshot");
        Session::RetiredWorld oldWorld;
        bytesBefore=allocations.load();
        watching=true;
        current.leavePlay(live,&oldWorld);
        watching=false;
        check(allocations==bytesBefore && !oldWorld.empty() && !current.playing() && !current.world().size() &&
              !current.bodyCount() && current.playSlots().empty() && current.document().objects.empty() &&
              !current.world().contains(old) && !current.world().contains(camera) && !stage.matches(editor),
              "A retired scene still exposed live storage");
        reject([&]{ current.enterPlay(current.revision()); });
        reject([&]{ current.select(current.revision(),{}); });
        reject([&]{ (void)stage.world(); });
    }
    editor.leavePlay(editor.revision());
    check(editor.world().size()==example().objects.size(),"Ordinary editing graph was discarded");
    std::cout << "Checked private graph lifetimes for direct, singleton and expanded levels over 768 ticks\n";
}

void parallelLoads() {
    constexpr uint32_t count=16384;
    Document large{count};
    large.objects.reserve(count);
    for (uint32_t i=count;i;--i)
        large.objects.push_back({{i,i-1,pose(1)},"Area"});
    const auto input=large.encode();
    Session current(example());
    current.enterPlay(current.revision());
    const auto playing=current.revision();
    const auto id=current.world().find(1);
    std::array<std::unique_ptr<LevelLoad>,4> jobs;
    for (auto& job : jobs) job=std::make_unique<LevelLoad>(current,playing);
    std::barrier start(5);
    std::array<std::future<void>,4> work;
    for (size_t i=0;i<work.size();++i) {
        work[i]=std::async(std::launch::async,[&,i]{
            start.arrive_and_wait();
            jobs[i]->prepare(input,{});
            jobs[i]->prime();
        });
    }
    start.arrive_and_wait();
    for (uint32_t tick=1;tick<=4096;++tick) {
        current.simulate(std::array{TransformEdit{id,pose(float(tick))}});
        check(current.world().world(id)==pose(float(tick)) && current.revision()==playing,
              "Play failed during a background load");
    }
    for (auto& task : work) task.get();
    for (size_t i=0;i<jobs.size();++i) {
        auto& next=jobs[i]->world();
        check(jobs[i]->matches(current) && next.world().world(next.world().find(count))==pose(float(count)) &&
              next.world().size()==count && !next.world().contains(id),"Wrong independently prepared hierarchy");
        for (size_t j=0;j<i;++j)
            check(!jobs[i]->matches(jobs[j]->world()) &&
                  jobs[j]->world().revision().generation!=next.revision().generation,"Shared generation");
    }
    current.leavePlay(playing);
    for (const auto& job : jobs) check(!job->matches(current),"Stale load survived stop");
    auto cost=jobs.front()->cost();
    std::cout << "Four simultaneous loads, each " << cost.objects << " objects, " << cost.inputBytes
              << " input bytes, parser peak " << cost.parserPeak << ", document " << cost.documentBytes
              << ", graphs " << cost.graphBytes << " and " << cost.indexBytes << " index bytes. "
              << "4096 current-world updates\n";
}
} // namespace

int main() {
    try {
        initialLevels();
        phases();
        budgets();
        allocationsAndLifetime();
        boundaries();
        transientLevels();
        parallelLoads();
        return 0;
    } catch (const std::exception& error) {
        watching=false;
        failAfter=SIZE_MAX;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
