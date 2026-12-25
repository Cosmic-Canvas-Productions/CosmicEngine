#include "SceneFixture.hpp"
#include <Core/WorkBatch.hpp>
#include <Scene/Session.hpp>
#include <Scene/SceneFile.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;

void catalogTransactions() {
    auto version=[](bool include,uint32_t slots=1,bool old=true){
        std::vector<Asset> entries{{AssetKind::Mesh,UINT64_MAX,"Box","box",slots},
                                   {AssetKind::Material,301,"Copper","copper"}};
        if (old) entries.push_back({AssetKind::Material,302,"Tin","tin"});
        if (include) {
            entries.push_back({AssetKind::Mesh,9,"Box","small",1});
            entries.push_back({AssetKind::Material,300,"Foil","foil"});
        }
        return AssetCatalog::fromEntries(std::move(entries));
    };
    Session scene(example());
    CatalogChange missing(scene.shareCatalog(),version(false,1,false));
    int calls{};
    auto publish=[&] { ++calls; };
    check(!missing.preservesBindings(),"First catalog assumed valid");
    reject([&]{scene.installCatalog(scene.revision(),missing,publish);});
    check(calls==0 && !scene.catalog(),"Published invalid initial catalog");
    auto prior=scene.setCatalog(scene.revision(),version(false));
    CatalogChange add(prior,version(true)), incompatible(prior,version(true,2)), removed(prior,version(true,1,false));
    check(add.preservesBindings() && !incompatible.preservesBindings() && !removed.preservesBindings(),
          "Catalog compatibility check missed a binding");
    const auto stale=scene.revision();
    scene.erase(stale,scene.world().find(1));
    const auto rev=scene.revision();
    const auto state=scene.documentState(), bytes=scene.historyBytes();
    reject([&]{scene.installCatalog(stale,add,publish);});
    reject([&]{scene.installCatalog(rev,incompatible,publish);});
    reject([&]{scene.installCatalog(rev,removed,publish);});
    reject([&]{scene.installCatalog(rev,missing,publish);});
    check(!calls && scene.shareCatalog()==prior,"Invalidated a deleted object or overwrote a newer catalog");
    reject<std::runtime_error>([&]{
        scene.installCatalog(rev,add,[&]{
            ++calls;
            reject([&]{scene.undo(rev);});
            reject([&]{scene.installCatalog(rev,add,publish);});
            throw std::runtime_error("Competing publication");
        });
    });
    check(calls==1 && scene.revision()==rev && scene.documentState()==state && scene.historyBytes()==bytes &&
          scene.shareCatalog()==prior && scene.canUndo(),"Failed publication changed the scene");
    const auto moved=std::move(add);
    reject([&]{scene.installCatalog(rev,add,publish);});
    scene.installCatalog(rev,moved,[&]{
        ++calls;
        check(scene.catalog()==prior.get() && scene.revision()==rev,"Visible partial catalog");
    });
    check(calls==2 && scene.catalog()!=prior.get() && scene.documentState()==state && scene.historyBytes()==bytes &&
          scene.revision().edit==rev.edit+1 && scene.canUndo(),"Installing new catalog damaged undo");
    reject([&]{scene.installCatalog(scene.revision(),moved,publish);});
    scene.undo(scene.revision());
    scene.setComponents(scene.revision(),scene.world().find(5),Mesh{9,{300}},{},{});
    scene.undo(scene.revision());
    CatalogChange older(scene.shareCatalog(),version(false));
    reject([&]{scene.installCatalog(scene.revision(),older,publish);});
    check(calls==2 && scene.canRedo(),"Missing a redo-only binding");
    scene.redo(scene.revision());
    reject([&]{scene.installCatalog(scene.revision(),older,publish);});
    check(calls==2,"Published with an unavailable binding");
    Session other(example());
    other.setCatalog(other.revision(),version(false));
    reject([&]{other.installCatalog(other.revision(),moved,publish);});
    check(calls==2,"Applied to a different project");
}

void fileTransactions() {
    auto input=example();
    auto& owner=input.objects.front();
    owner.scripts={29};
    owner.scriptFields=ScriptFields({{29,1,0.25f}});
    const auto json=input.encode();
    const auto rules=std::array{ScriptRule{29},ScriptRule{29,1,ScriptRule::Kind::Float,0,1}};
    Session scene(example()), wrong(example());
    scene.setCatalog(scene.revision(),AssetCatalog::fromEntries({
        {AssetKind::Mesh,UINT64_MAX,"Box","box",1},
        {AssetKind::Material,301,"Copper","copper"},
        {AssetKind::Material,302,"Tin","tin"}}));
    const auto root=scene.world().find(1);
    scene.rename(scene.revision(),root,"Stage");
    scene.rename(scene.revision(),root,"Working title");
    scene.undo(scene.revision());
    const auto earlier=scene.revision();
    const auto current=scene.document().encode();
    const auto retained=scene.historyBytes();
    const auto catalog=scene.catalog();
    const auto outline=scene.outlineRevision();
    const auto content=scene.documentState();
    SceneLoad pending(scene,earlier);
    reject([&] { (void)pending.count(); });
    reject([&] { pending.commit(scene); });
    reject<std::exception>([&] { pending.prepare("{",rules); });
    reject<std::exception>([&] { pending.prepare(json,std::span<const ScriptRule>{}); });
    auto bad=input;
    bad.objects.front().mesh->materials={400};
    reject<std::exception>([&] { pending.prepare(bad.encode(),rules); });
    bad=input;
    bad.objects.front().scriptFields=ScriptFields({{29,1,1.25f}});
    reject<std::exception>([&] { pending.prepare(bad.encode(),rules); });
    check(scene.revision()==earlier && current==scene.document().encode() && retained==scene.historyBytes() &&
          scene.canUndo() && scene.canRedo() && scene.documentState()==content,"Failed load changed the current file");
    pending.prepare(json,rules);
    reject([&] { pending.prepare(json,std::nullopt); });
    reject([&] { pending.commit(wrong); });
    check(pending.count()==5,"Wrong candidate count");
    SceneLoad sibling(scene,earlier);
    sibling.prepare(json,std::nullopt);
    pending.commit(scene);
    check(scene.document().encode()==json && scene.documentState()!=content && scene.catalog()==catalog &&
          scene.revision().generation!=earlier.generation && scene.outlineRevision()!=outline &&
          !scene.canUndo() && !scene.canRedo() && scene.historyBytes()==0 && scene.selection()==0,
          "The replacement scene or undo state was incorrect");
    reject([&] { sibling.commit(scene); });
    reject([&] { pending.commit(scene); });
    reject([&] { scene.select(scene.revision(),root); });
    SceneLoad stale(scene,scene.revision());
    stale.prepare(current,rules);
    scene.rename(scene.revision(),scene.world().find(4),"New edit");
    reject([&] { stale.commit(scene); });
    check(scene.document().objects.front().name=="New edit" && scene.canUndo(),"Concurrent edit lost on open");

    Document many{650};
    for (unsigned i=1;i<=650;++i) many.objects.push_back({{i,0,pose(float(i))},"Label"});
    Session large(std::move(many));
    const auto baseline=large.document().encode();
    SceneCopy pages(large);
    check(!pages.append(large),"Expected a paged copy");
    reject([&] { (void)pages.encode(); });
    large.select(large.revision(),large.world().find(1));
    large.enterPlay(large.revision());
    large.simulate(std::array{TransformEdit{large.world().find(1),pose(14)}});
    check(!pages.append(large),"Two pages included too many objects");
    check(pages.append(large) && pages.encode()==baseline,"Saved play state entered authored file");
    reject([&] { SceneLoad invalid(large,large.revision()); });
    large.leavePlay(large.revision());
    SceneCopy changing(large);
    check(!changing.append(large),"Early completion");
    large.rename(large.revision(),large.world().find(1),"Updated");
    reject([&] { (void)changing.append(large); });
    large.undo(large.revision());
    reject([&] { (void)changing.append(large); });
    check(pages.encode()==baseline,"Finished copy changed after edit");
    SceneCopy another(large);
    reject([&] { (void)another.append(wrong); });
    SceneCopy interrupted(large);
    const auto next=large.create(large.revision(),{{},"Transient"});
    large.undo(large.revision());
    check(large.document().lastId==next,"Lost high water mark");
    reject([&] { (void)interrupted.append(large); });
    SceneLoad blank(large,large.revision());
    blank.prepare(Document{}.encode(),rules);
    blank.commit(large);
    SceneCopy empty(large);
    check(empty.complete() && empty.encode()==Document{}.encode(),"Empty file round trip failed");
    std::cout << "Staged opening, retired worlds, script and mesh checks, paged copies and play isolation passed\n";
}

void commands() {
    Session session(example()), other(example());
    const auto camera = session.world().find(2);
    const auto first = session.world().find(4);
    const auto old = session.revision();
    session.select(old,first);
    reject([&] { session.erase(old,first); });
    reject([&] { session.erase(other.revision(),first); });
    reject([&] { session.select(session.revision(),other.world().find(4)); });
    check(!session.canUndo() && session.selection() == 4,"Stale tool changed selection");
    session.transform(session.revision(),std::array{Transform{1,0,pose(2)},Transform{4,5,pose(1)}});
    const auto moved = session.document().encode();
    check(session.world().world(camera) == pose(2,0,4) && session.world().world(first) == pose(6),
          "Grouped transform did not reach camera and mesh");
    const auto revision = session.revision();
    reject([&] { session.transform(revision,std::array{Transform{1,0,pose(5)},Transform{5,4,pose(0)}}); });
    check(moved == session.document().encode() && session.revision() == revision,"Bad edit changed document");
    session.erase(revision,session.world().find(5));
    check(session.selection() == 0 && !session.world().find(5) && !session.world().find(4) &&
          !session.world().contains(camera),"Subtree removal retained stale objects");
    session.undo(session.revision());
    check(session.document().encode() == moved && session.selection() == 4 && !session.world().contains(first),
          "Undo changed authored IDs or reused runtime handles");
    session.undo(session.revision());
    check(session.document().encode() == example().encode() && !session.canUndo(),"Grouped undo failed");
    session.redo(session.revision());
    session.redo(session.revision());
    check(session.document().objects.size() == 3 && !session.canRedo(),"Subtree redo failed");
    session.undo(session.revision());
    const auto branchPoint = session.revision();
    reject([&] { (void)session.create(branchPoint,{{0,42,pose(5)},"Invalid"}); });
    check(session.canRedo() && session.revision() == branchPoint && session.document().lastId == 17,
          "Failed creation consumed an ID or cleared redo");
    const auto created = session.create(branchPoint,{{0,1,pose(3)},"New"});
    session.undo(session.revision());
    const auto next = session.create(session.revision(),{{0,1,pose(4)},"Branch"});
    check(!session.canRedo() && next == 19 && next > created && session.selection() == next,
          "History branch recycled an object ID");
    auto restored = Document::decode(session.document().encode());
    Session reload(std::move(restored));
    check(!reload.world().contains(session.world().find(next)) && reload.world().find(next) &&
          reload.document().lastId == 19,"Reload inherited runtime state");
}

void isolation() {
    Session session(example());
    const auto child = session.world().find(4);
    session.select(session.revision(),child);
    session.transform(session.revision(),std::array{Transform{1,0,pose(42)}});
    const auto authored = session.document().encode();
    const auto bytes = session.historyBytes();
    for (unsigned i = 0; i < 128; ++i) {
        const auto old = session.revision();
        session.enterPlay(old);
        check(!session.world().contains(child) && !session.canUndo() && !session.canRedo(),"Edit world leaked into play");
        const auto active = session.world().find(4);
        const auto now = session.revision();
        reject([&] { session.simulate(std::array{TransformEdit{child,pose(3),{}}}); });
        reject([&] { session.erase(now,active); });
        reject([&] { session.undo(now); });
        session.simulate(std::array{TransformEdit{active,pose(2),{}}});
        check(session.world().world(active) == pose(44) && session.document().encode() == authored,
              "Play state modified source data");
        session.leavePlay(now);
        reject([&] { session.erase(old,child); });
        check(session.world().world(child) == pose(42) && session.selection() == 4 &&
              !session.world().contains(active) && session.historyBytes() == bytes,"Play did not restore editing");
    }
    session.undo(session.revision());
    check(session.world().world(child) == pose(0),"Play session changed edit history");
    reject([&] { session.simulate({}); });
}

void mountedEdit() {
    auto source=example();
    source.objects[1].mount=ActorMount({8,3,pose(0,0,4)});
    constexpr uint8_t flags=Object::hidden|Object::unselectable;
    source.objects[1].nodeFlags=flags;
    Session scene(source);
    const auto camera=[&] { return scene.world().find(2); };
    const auto& mount=source.objects[1].mount;
    const auto intact=[&](ObjectId id) {
        const auto& row=scene.document().objects[scene.world().find(id).slot];
        return row.mount==mount && row.nodeFlags==flags;
    };
    scene.setComponents(scene.revision(),camera(),{},Camera{.75f},{});
    check(intact(2),"Lens edit detached the camera from its actor");
    scene.undo(scene.revision());
    check(intact(2) && scene.document().objects[1].camera==source.objects[1].camera,
          "Undo did not restore the mounted camera");
    scene.redo(scene.revision());
    const auto frozen=scene.snapshot();
    check(intact(2) && frozen.objects[1].mount==mount && frozen.objects[1].nodeFlags==flags &&
          frozen.objects[1].camera==Camera{.75f},
          "Snapshot or redo detached the mounted camera");
    const auto copy=scene.duplicate(scene.revision(),camera());
    const auto group=scene.editBranches(scene.revision(),std::array{camera(),scene.world().find(copy)},true);
    check(intact(copy) && group.size()==2 && intact(group[0]) && intact(group[1]),
          "Single or multi-branch duplication lost local flags or mounts");
    scene.editVisuals(scene.revision(),{},{{camera(),{},Camera{.9f},{}}},nullptr);
    SceneCopy paged(scene);
    while (!paged.append(scene)) {}
    check(intact(2) && paged.encode()==scene.document().encode() && frozen.objects[1].camera==Camera{.75f},
          "Live edit or paged copy changed the frozen camera");
}

void copiesAndComponents() {
    auto source = example();
    source.objects.front().scripts = {101,102};
    Session scene(source);
    const auto mesh = scene.world().find(4);
    const auto camera = scene.world().find(2);
    scene.select(scene.revision(),camera);
    const auto prior = scene.revision();
    reject([&] { scene.setComponents(prior,mesh,Mesh{305,{}},{},{}); });
    reject([&] { scene.setComponents(prior,mesh,{},Camera{4},{}); });
    reject([&] { scene.setComponents(prior,mesh,{},{},PointLight{{-1,2,3}}); });
    check(scene.revision() == prior && !scene.canUndo() && scene.componentRevision() == 0,
          "Invalid components changed the revision");
    scene.setComponents(prior,mesh,Mesh{312,{50,51}},Camera{.93f},PointLight{{4,5,6}});
    const auto changed = scene.document().encode();
    const auto current = scene.revision();
    scene.setComponents(current,mesh,Mesh{312,{50,51}},Camera{.93f},PointLight{{4,5,6}});
    check(scene.revision() == current && scene.componentRevision() == 1 && scene.world().contains(mesh),
          "Equal components invalidated the graph or history");
    scene.undo(current);
    check(scene.document().encode() == source.encode() && scene.componentRevision() == 2,
          "Component undo lost data");
    scene.redo(scene.revision());
    check(scene.document().encode() == changed,"Component redo lost data");
    const auto branch = scene.duplicate(scene.revision(),scene.world().find(1));
    check(branch == 18 && scene.selection() == branch && scene.world().size() == 10 &&
          scene.document().lastId == 22 && !scene.world().contains(mesh),"Duplicated wrong hierarchy");
    const auto root = scene.world().find(branch);
    size_t original=0;
    for (uint32_t slot = 6; slot < 10; ++slot) {
        const auto& object = scene.document().objects[slot];
        while (original<source.objects.size() && source.objects[original].transform.parent!=1) ++original;
        check(original<source.objects.size() && object.name==source.objects[original++].name,
              "Copy reversed the displayed order of siblings");
        check(scene.world().parent(scene.world().at(slot)) == root,"Copy kept a link to the original");
        if (object.name == "First") check(object.camera && object.light && object.mesh &&
            object.mesh->materials.size() == 2 && object.scripts == source.objects.front().scripts,
            "Components lost during duplication");
    }
    const auto copied = scene.document().encode();
    scene.undo(scene.revision());
    check(scene.world().size() == 5 && scene.selection() == 2 && scene.document().lastId == 22,
          "Copy undo broke the selection or high water mark");
    scene.redo(scene.revision());
    check(scene.document().encode() == copied,"Copy redo changed IDs or hierarchy");
    scene.undo(scene.revision());
    reject([&] { scene.setComponents(scene.revision(),mesh,{},{},{}); });
    const auto single = scene.duplicate(scene.revision(),scene.world().find(4));
    check(single == 23 && scene.world().parent(scene.world().find(single)) == scene.world().find(1),
          "Single copy reused an ID or changed its parent");
    source.lastId = UINT64_MAX-2;
    Session exhausted(source);
    reject<std::overflow_error>([&] { exhausted.duplicate(exhausted.revision(),exhausted.world().find(1)); });
    check(!exhausted.canUndo() && exhausted.world().size() == 5,"Partial copy on ID exhaustion");
}

void creationBatches() {
    Session scene(example());
    scene.select(scene.revision(),scene.world().find(4));
    const auto previous = scene.revision();
    const auto oldHandle = scene.world().find(5);
    // Both forward and backward references, plus an existing parent.
    std::vector<Creation> group{
        {{{0,0,pose(1)},"Leaf",Mesh{2,{9,10}},{},{},{100,200}},2},
        {{{0,5,pose(2)},"Pivot"},{}},
        {{{0,0,pose(4)},"Light",{},{},PointLight{}},1},
        {{{0,0,pose(8)},"Camera",{},Camera{}},0}
    };
    const auto first = scene.createBatch(previous,group);
    const auto& graph = scene.world();
    check(first == 18 && scene.selection() == first && scene.document().lastId == 21 &&
          scene.revision().edit == previous.edit+1 && !graph.contains(oldHandle) && graph.size() == 9,
          "Batch identity, revision or selection");
    check(graph.world(graph.find(21)) == pose(18) && scene.document().objects[5].transform.parent == 20,
          "Forward reference resolved to the wrong entity");
    const auto encoded = scene.document().encode();
    check(Document::decode(encoded).encode() == encoded,"Lost group bindings during serialization");
    reject([&] { (void)scene.createBatch(previous,group); });
    scene.undo(scene.revision());
    const auto restored = scene.revision();
    const auto bytes = scene.historyBytes();
    check(!scene.canUndo() && scene.canRedo() && scene.selection() == 4 && scene.world().size() == 5 &&
          scene.document().lastId == 21,"One undo did not remove the entire group");
    const auto original = scene.document().encode();
    const auto invalid = [&](auto mutate) {
        auto copy = group;
        mutate(copy);
        reject([&] { (void)scene.createBatch(restored,std::move(copy)); });
        check(scene.revision() == restored && scene.historyBytes() == bytes && scene.selection() == 4 &&
              scene.canRedo() && !scene.canUndo() && scene.document().encode() == original,
              "Rejected creation changed the document, IDs or history");
    };
    invalid([](auto& copy) { copy.clear(); });
    invalid([](auto& copy) { copy[3].object.transform.id = 42; });
    invalid([](auto& copy) { copy[3].parentIndex = 4; });
    invalid([](auto& copy) { copy[3].parentIndex = 3; });
    invalid([](auto& copy) { copy[1].object.transform.parent = 0; copy[1].parentIndex = 3; });
    invalid([](auto& copy) { copy[1].parentIndex = 0; });
    invalid([](auto& copy) { copy[1].object.transform.parent = 11; });
    invalid([](auto& copy) { copy[3].parentIndex.reset(); copy[3].object.transform.parent = 22; });
    invalid([](auto& copy) { copy[3].object.transform.local = glm::mat4(0); });
    invalid([](auto& copy) { copy[3].object.scripts = {5,5}; });
    invalid([](auto& copy) { copy[3].object.name.assign("A\0B",3); });
    scene.redo(restored);
    check(scene.document().encode() == encoded && scene.selection() == first,
          "Redo lost group order or assigned new IDs");
    scene.enterPlay(scene.revision());
    reject([&] { (void)scene.createBatch(scene.revision(),group); });
    scene.leavePlay(scene.revision());
    scene.undo(scene.revision());
    check(scene.createBatch(scene.revision(),group) == 22 && !scene.canRedo(),"Creation reused undone IDs");

    Session limited(example(),sizeof(Object));
    reject<std::length_error>([&] { (void)limited.createBatch(limited.revision(),group); });
    check(!limited.canUndo() && limited.document().lastId == 17,"Over-budget creation consumed IDs");
    auto almostFull = example();
    almostFull.lastId = UINT64_MAX-3;
    Session edge(std::move(almostFull));
    reject<std::overflow_error>([&] { (void)edge.createBatch(edge.revision(),group); });
    group.pop_back();
    check(edge.createBatch(edge.revision(),group) == UINT64_MAX-2 &&
          edge.world().world(edge.world().find(UINT64_MAX)) == pose(9),"Last valid creation ID overflowed");
    edge.undo(edge.revision());
    reject<std::overflow_error>([&] { (void)edge.create(edge.revision(),{{},"Overflow"}); });
}

void scatteredHistory() {
    // Independent of the graph traversal. Parent IDs form a binary heap,
    // but siblings and whole subtrees are scattered in file order.
    Document source{257};
    for (ObjectId i = 1; i <= source.lastId; ++i) {
        Object object{{i,i/2,pose(float(i))},"Object with retained storage "+std::to_string(i),
                      Mesh{2,{i,i+1}},{},{},{100+i,1000+i}};
        source.objects.push_back(std::move(object));
    }
    std::mt19937 random(272448);
    std::ranges::shuffle(source.objects,random);
    const auto original = source.encode();
    Session scene(source);
    for (ObjectId cut = 1; cut <= 128; ++cut) {
        auto expected = source;
        std::erase_if(expected.objects,[&](const Object& object) {
            auto id = object.transform.id;
            while (id > cut) id /= 2;
            return id == cut;
        });
        const auto remaining = expected.encode();
        scene.select(scene.revision(),scene.world().find(cut));
        scene.erase(scene.revision(),scene.world().find(cut));
        for (int repeat = 0; repeat < 2; ++repeat) {
            if (repeat) scene.redo(scene.revision());
            check(!scene.selection() && scene.document().encode() == remaining,
                  "Removal lost an unrelated object or changed document order");
            scene.undo(scene.revision());
            check(scene.selection() == cut && scene.document().encode() == original,
                  "Restore corrupted a noncontiguous subtree");
            for (const auto& object : source.objects) {
                const auto& graph = scene.world();
                float x = 0;
                for (auto id = object.transform.id; id; id /= 2) x += float(id);
                check(graph.world(graph.find(object.transform.id)) == pose(x),"Restore misplaced a world matrix");
            }
        }
    }
}

void scriptCompatibility() {
    using K = ScriptRule::Kind;
    constexpr AssetId id = 9'007'199'254'740'997ull;
    const std::array rules{
        ScriptRule{17}, ScriptRule{id},
        ScriptRule{id,1,K::Boolean}, ScriptRule{id,2,K::Integer,INT32_MIN,INT32_MAX},
        ScriptRule{id,3,K::Float,-0.1f,0.1f}, ScriptRule{id,4,K::Vector3},
        ScriptRule{id,5,K::Reference}, ScriptRule{id,6,K::Text}};
    auto content = example();
    auto& owner = content.objects.front();
    owner.scripts = {id,17};
    owner.scriptFields = ScriptFields({{id,1,false},{id,2,INT32_MAX},{id,3,0.1f},{id,4,glm::vec3{3}},
                                        {id,5,ObjectReference{2}},{id,6,std::string{"Panel"}}});
    Session project(content);
    auto publish = [&] {
        const auto revision = project.revision();
        const auto before = project.document().encode();
        const auto selection = project.selection();
        const auto bytes = project.historyBytes();
        const auto undo = project.canUndo(), redo = project.canRedo();
        const auto components = project.componentRevision();
        project.refreshScripts(revision,rules);
        check(project.revision()==Revision{revision.generation,revision.edit+1} &&
              project.componentRevision()==components+1 && project.document().encode()==before &&
              project.historyBytes()==bytes && project.selection()==selection &&
              project.canUndo()==undo && project.canRedo()==redo,"Script publication changed the scene");
        reject([&] { project.refreshScripts(revision,rules); });
    };
    auto invalid = [&](std::span<const ScriptRule> schema) {
        const auto before = project.document().encode();
        const auto revision = project.revision();
        const auto components = project.componentRevision();
        const auto bytes = project.historyBytes();
        reject([&] { project.refreshScripts(revision,schema); });
        check(revision==project.revision() && components==project.componentRevision() &&
              bytes==project.historyBytes() && before==project.document().encode(),"Partial script replacement");
    };
    publish();
    invalid({});
    invalid(std::span(rules).subspan(1));
    for (size_t i=0; i<rules.size(); ++i) {
        auto candidate = rules;
        candidate[i].script=0;
        invalid(candidate);
        candidate = rules;
        candidate[i].kind=K(99);
        invalid(candidate);
        if (i) {
            candidate = rules;
            candidate[i] = candidate[i-1];
            invalid(candidate);
        }
    }
    auto changed = rules;
    changed[7].kind=K::Vector3;
    invalid(changed);
    changed=rules;
    changed[4].maximum=0.1; // Not an exact float endpoint.
    invalid(changed);
    changed[4].maximum=std::numeric_limits<double>::quiet_NaN();
    invalid(changed);
    changed=rules;
    changed[3].minimum=0.5;
    invalid(changed);
    changed[3].minimum=0;
    changed[3].maximum=INT32_MAX-1;
    invalid(changed);
    project.select(project.revision(),project.world().find(4));
    project.setScriptFields(project.revision(),project.world().find(4),id,std::array{ScriptField{id,2,0}});
    invalid(changed); // Undo would restore the old maximum.
    project.setScriptFields(project.revision(),project.world().find(4),id,std::array{ScriptField{id,2,INT32_MIN}});
    project.undo(project.revision());
    changed=rules;
    changed[3].minimum=0;
    invalid(changed); // Only redo can reach the negative value.
    publish();
    project.redo(project.revision());
    check(std::get<int32_t>(project.document().objects.front().scriptFields.all().front().value)==INT32_MIN,
          "Script replacement discarded redo");
    project.setScripts(project.revision(),project.world().find(4),{});
    invalid({});
    publish();
    project.enterPlay(project.revision());
    invalid(rules);
    project.leavePlay(project.revision());
    // Cover a deleted object even when no field edit has ever occurred.
    Session erased(content);
    erased.erase(erased.revision(),erased.world().find(4));
    reject([&] { erased.refreshScripts(erased.revision(),{}); });
    erased.refreshScripts(erased.revision(),rules);
    erased.undo(erased.revision());
    check(erased.document().encode()==content.encode(),"Reload invalidated the deleted component");
    Session fresh(example());
    std::vector<ScriptRule> many{{id}};
    for (uint32_t i=1; i<=64; ++i) many.push_back({id,i,K::Text});
    fresh.refreshScripts(fresh.revision(),many);
    many.push_back({id,65,K::Text});
    reject([&] { fresh.refreshScripts(fresh.revision(),many); });
    fresh.refreshScripts(fresh.revision(),{});
    std::cout << "Script schema, deleted objects, all field types and both sides of history passed\n";
}

void editorVersions() {
    Session scene(example());
    const auto first = scene.world().find(4);
    const auto initial = scene.documentState(), outline = scene.outlineRevision();
    scene.select(scene.revision(),first);
    check(scene.documentState()==initial && scene.outlineRevision()==outline,"Selection dirtied the document");
    const auto parent = scene.document().objects[first.slot].transform.parent;
    scene.transform(scene.revision(),std::array{Transform{4,parent,pose(2)}});
    const auto moved = scene.documentState();
    check(moved!=initial && scene.outlineRevision()==outline,"Moving an object rebuilt the hierarchy");
    scene.rename(scene.revision(),first,"North");
    const auto renamed = scene.documentState();
    check(renamed!=moved && scene.outlineRevision()==outline+1,"Rename did not refresh the tree");
    scene.undo(scene.revision());
    check(scene.documentState()==moved && scene.outlineRevision()==outline+2,"Undo lost the saved point");
    scene.redo(scene.revision());
    check(scene.documentState()==renamed && scene.outlineRevision()==outline+3,"Redo lost the save point");
    std::array<uint32_t,Session::maxOutlineChanges> slots{};
    check(scene.outlineChanges(outline,slots)==3 && slots[0]==first.slot &&
          slots[1]==first.slot && slots[2]==first.slot,"A rename or its history lost the affected row");
    check(scene.outlineChanges(outline,std::span(slots).first(2))==0,"Truncated change history");
    scene.undo(scene.revision());
    scene.transform(scene.revision(),std::array{Transform{4,5,pose(2)}});
    const auto branch = scene.documentState();
    const auto tree = scene.outlineRevision();
    check(!scene.outlineChanges(outline,slots),"Reparent reused stale hierarchy");
    check(branch!=initial && branch!=renamed && branch!=moved && tree==outline+5,
          "History branch reused a save point or missed a parent change");
    scene.enterPlay(scene.revision());
    scene.leavePlay(scene.revision());
    check(scene.documentState()==branch && scene.outlineRevision()==tree,"Playing dirtied a document");
    const auto allocated = scene.duplicate(scene.revision(),first);
    scene.undo(scene.revision());
    check(scene.documentState()==branch && scene.outlineRevision()==tree+2 && scene.document().lastId>=allocated,
          "Undoing a clone lost the allocated ID");
    check(!scene.outlineChanges(tree,slots),"Membership change used stale slots");
    const auto start = scene.outlineRevision();
    for (size_t i=0;i<slots.size()+1;++i) {
        const auto id = i%2 ? 2 : 4;
        scene.rename(scene.revision(),scene.world().find(id),"Object " + std::to_string(i));
    }
    check(!scene.outlineChanges(start,slots) && scene.outlineChanges(start+1,slots)==slots.size(),
          "Outline ring accepted a missing edit or lost its oldest change");
    for (size_t i=0;i<slots.size();++i)
        check(slots[i]==scene.world().find(i%2 ? 4 : 2).slot,"Outline ring changed order");
}

void renameHistory() {
    Session scene(example()), foreign(example());
    const auto first = scene.world().find(4);
    scene.select(scene.revision(),scene.world().find(2));
    const auto before = scene.document().encode();
    const auto revision = scene.revision();
    const auto components = scene.componentRevision();
    const auto name = std::string(1022,'A') + "\xce\xa9";
    reject([&] { scene.rename(revision,foreign.world().find(4),name); });
    reject([&] { scene.rename(revision,first,name+"Z"); });
    reject([&] { scene.rename(revision,first,"\xff"); });
    reject([&] { scene.rename(revision,first,std::string_view("a\0b",3)); });
    scene.rename(revision,first,scene.document().objects[first.slot].name);
    check(scene.revision() == revision && !scene.canUndo(),"Rejected or redundant name made history");
    scene.rename(revision,first,name);
    const auto after = scene.document().encode();
    check(scene.selection()==2 && before!=after && scene.document().objects[first.slot].name == name &&
          scene.historyBytes() >= name.size() && scene.componentRevision()==components,
          "Name edit discarded state or invalidated publication");
    reject([&] { scene.rename(revision,first,"stale"); });
    scene.erase(scene.revision(),first);
    scene.undo(scene.revision());
    reject([&] { scene.rename(scene.revision(),first,"stale entity"); });
    check(scene.document().encode()==after,"The deleted name was lost");
    scene.undo(scene.revision());
    check(scene.document().encode()==before && scene.canRedo(),"Rename undo lost the initial object");
    scene.redo(scene.revision());
    check(scene.document().encode()==after && scene.canRedo(),"Rename redo failed");
    scene.enterPlay(scene.revision());
    reject([&] { scene.rename(scene.revision(),scene.world().find(4),"play"); });
    scene.leavePlay(scene.revision());
    scene.rename(scene.revision(),scene.world().find(4),"");
    check(!scene.canRedo() && scene.document().objects[first.slot].name.empty(),"Failed to clear name");
    Session tiny(example(),32);
    reject([&] { tiny.rename(tiny.revision(),tiny.world().find(2),name); });
    check(!tiny.canUndo() && tiny.document().encode()==before,"Rename ignored history budget");
}

// Independently compile every result. In addition to transforms this
// validates references, including owners that moved to another mask word.
void compareMembership(const Session& scene, bool changed) {
    auto fresh=scene.document().compile();
    const auto& world=scene.world();
    std::vector<uint32_t> actors;
    for (uint32_t slot=0;slot<world.size();++slot) {
        const auto& object=scene.document().objects[slot];
        if (!object.scripts.empty() || object.body) actors.push_back(slot);
    }
    std::ranges::sort(actors,{},[&](uint32_t i){return scene.document().objects[i].transform.id;});
    check(actors==scene.playSlots(),"Play membership differs from a full object scan");
    check(world.size()==fresh->size(),"Compacted size differs");
    check(!scene.selection() || world.find(scene.selection()),"Missing selection");
    if (changed) check(!world.revision() && world.affected().size()==world.size(),"Incomplete fresh generation");
    for (uint32_t slot=0; slot<world.size(); ++slot) {
        const auto row=world.at(slot), model=fresh->at(slot);
        const auto before=world.parent(row), after=fresh->parent(model);
        check(bool(before)==bool(after) && (!before || before.slot==after.slot) &&
              fresh->id(model)==world.id(row) && world.find(fresh->id(model))==row &&
              world.world(row)==fresh->world(model) && world.local(row)==fresh->local(model),
              "Compacted world differs from a fresh compilation");
        if (changed) check(world.affected()[slot]==slot,"Invalid change order after structural edit");
    }
}

void playFork() {
    Session blank(Document{});
    blank.enterPlay(blank.revision());
    compareMembership(blank,true);
    blank.leavePlay(blank.revision());
    blank.create(blank.revision(),{{},"First"});
    compareMembership(blank,true);

    // Non-monotonic ids, late parents, reparented siblings, wide levels.
    constexpr uint32_t count=8193;
    Document source{count};
    source.objects.reserve(count);
    for (uint32_t i=1;i<=count;++i)
        source.objects.push_back({{i,i<=2 ? 0u : (i<=32 ? 1u : 3u+i%30),pose(float(i%11))},"Node"});
    std::mt19937 dice(614);
    std::ranges::shuffle(source.objects,dice);
    Session scene(std::move(source));
    scene.transform(scene.revision(),std::array{Transform{11,2,pose(7)}});
    scene.transform(scene.revision(),std::array{Transform{11,1,pose(7)}});
    cosmic::WorkBatch team(4);
    for (uint32_t round=0;round<6;++round) {
        const auto& edit=scene.world();
        const auto root=edit.find(1);
        const auto origin=edit.revision();
        auto changed=std::vector(edit.affected().begin(),edit.affected().end());
        const auto canonical=scene.document().compile();
        scene.enterPlay(scene.revision());
        compareMembership(scene,true);
        const auto& game=scene.world();
        const auto actor=game.find(1);
        check(!game.contains(root) && !edit.contains(actor) &&
              game.subtree(actor)==canonical->subtree(canonical->find(1)),
              "A play session inherited edit handles or a different traversal");
        std::vector<TransformEdit> moves;
        moves.reserve(game.size());
        for (uint32_t i=0;i<game.size();++i)
            moves.push_back({game.at(i),pose(1),{}});
        scene.simulate(moves,&team);
        check(game.world(game.find(33))==pose(3) && edit.world(root)==pose(1),
              "A dense update lost the hierarchy or changed the edit graph");
        const auto node=game.find(7);
        reject([&]{scene.simulate(std::array{TransformEdit{actor,{},node}},&team);});
        if (round%2) {
            scene.simulate(std::array{TransformEdit{node,{},game.find(2)}},&team);
            check(game.parent(node)==game.find(2),"Changing play topology failed");
            scene.simulate(moves,&team);
        }
        check(edit.revision()==origin && std::ranges::equal(edit.affected(),changed),
              "Simulation modified the edit change list");
        scene.leavePlay(scene.revision());
        check(&scene.world()==&edit && scene.world().contains(root) && !scene.world().contains(actor) &&
              scene.world().revision()==origin && std::ranges::equal(scene.world().affected(),changed),
              "Leaving play damaged the original editor state");
        compareMembership(scene,false);
        scene.createBatch(scene.revision(),std::vector<Creation>(31));
        compareMembership(scene,true);
        scene.undo(scene.revision());
        compareMembership(scene,true);
        scene.transform(scene.revision(),std::array{Transform{11,1,pose(float(round))}});
    }
}

void playOrder() {
    // All the children precede both parents. Force a traversal plan in
    // the editor before each fork, including after arbitrary link changes.
    constexpr uint32_t count=4099;
    Document source{count};
    source.objects.reserve(count);
    for (uint32_t id=1; id<=count; ++id)
        source.objects.push_back({{id,id<count-1 ? count : 0u,pose(float(id%11))},"Shape"});
    Session scene(std::move(source));
    cosmic::WorkBatch team(4);
    std::mt19937 dice(771);
    auto verify=[&] {
        scene.transform(scene.revision(),std::array{Transform{count,0,pose(4)},Transform{count-1,0,pose(5)}});
        const auto expected=scene.document().compile();
        const auto& original=scene.world();
        const auto a=original.find(count), b=original.find(count-1);
        const auto left=original.subtree(a), right=original.subtree(b);
        scene.enterPlay(scene.revision());
        const auto& play=scene.world();
        for (auto id : {count,count-1}) {
            const auto root=play.find(id), ref=expected->find(id);
            check(play.subtree(root)==expected->subtree(ref),"Play changed the loaded sibling order");
        }
        const std::array motion{TransformEdit{play.find(count),pose(3),{}},
                                TransformEdit{play.find(count-1),pose(9),{}}};
        scene.simulate(motion,&team);
        const std::array serial{TransformEdit{expected->find(count),pose(3),{}},
                                TransformEdit{expected->find(count-1),pose(9),{}}};
        expected->apply(serial);
        check(std::ranges::equal(play.matrices(),expected->matrices()) &&
              std::ranges::equal(play.affected(),expected->affected()),"A reused plan moved different rows");
        scene.leavePlay(scene.revision());
        check(original.subtree(a)==left && original.subtree(b)==right &&
              original.world(a)==pose(4) && original.world(b)==pose(5),"Play reordered authored links");
    };
    verify();
    std::vector<Transform> children;
    for (uint32_t id=1; id<count-1; ++id) children.push_back({id,0,pose(float(id%11))});
    for (uint32_t round=0; round<10; ++round) {
        std::ranges::shuffle(children,dice);
        for (auto& child : children)
            child.parent=round==8 ? 0u : (round==9 ? count : count-(dice()%2));
        if (round==9) std::ranges::sort(children,{},&Transform::id);
        scene.transform(scene.revision(),children);
        verify();
    }
    // A non-tail restore rebuilds every link. A new out-of-order child
    // must be detected even after exercising the compacted fast path.
    scene.erase(scene.revision(),scene.world().find(2));
    scene.undo(scene.revision());
    verify();
    scene.transform(scene.revision(),std::array{Transform{2,count-1,pose(1)}});
    scene.transform(scene.revision(),std::array{Transform{2,count,pose(1)}});
    verify();
}

void interleavedReferences() {
    // Deleting an out-of-order subtree shifts different owners by
    // different distances. A second deletion probes the updated owner
    // bits, including cross-word moves in both directions after undo.
    constexpr auto count=521u;
    const auto key=[](uint32_t slot) { return UINT64_MAX-slot; };
    for (uint32_t stride : {2u,3u,7u,31u,63u,64u,65u,127u,254u}) {
        for (const auto start : {0u,1u,63u,64u}) {
            Document source{UINT64_MAX};
            const auto root=start+((count-1-start)/stride)*stride;
            const auto other=start+1;
            for (uint32_t i=0; i<count; ++i) {
                const auto removed=i>=start && (i-start)%stride==0;
                Object item{{key(i),removed && i!=root ? key(root) : 0,pose(float(i))},"Link",{}, {}, {},{7}};
                if (i%5) item.scriptFields=ScriptFields({{7,1,ObjectReference{key((i*23+129)%count)}},
                    {7,2,ObjectReference{key(other)}},{7,3,ObjectReference{key(root)}}});
                source.objects.push_back(std::move(item));
            }
            Session session(std::move(source));
            const auto original=session.document().encode();
            const auto* poses=session.world().matrices().data();
            auto erase=[&](uint32_t slot) {
                const auto entity=session.world().find(key(slot));
                session.erase(session.revision(),entity);
                check(!session.world().contains(entity) && poses==session.world().matrices().data(),
                      "Dispersed deletion rebuilt the graph or reused old handles");
                compareMembership(session,true);
                for (const auto& kept : session.document().objects)
                    for (const auto& field : kept.scriptFields.all()) {
                        const auto ref=std::get<ObjectReference>(field.value);
                        check(!ref.id || session.world().find(ref.id),"Dispersed deletion retained a dead link");
                    }
            };
            auto undo=[&] {
                session.undo(session.revision());
                check(poses==session.world().matrices().data(),"Dispersed restore rebuilt the graph");
                compareMembership(session,true);
            };
            erase(root);
            erase(other);
            undo();
            undo();
            check(original==session.document().encode(),"Dispersed restore lost a reference");
            erase(other);
            erase(root);
            undo();
            undo();
            check(original==session.document().encode(),"Reversed restore lost a reference");
        }
    }
}

void rangeHistory() {
    // IDs deliberately disagree with slot order, and restored children
    // precede their parents. Exercise both directions around word boundaries.
    constexpr auto base=ObjectId{1}<<62;
    const auto key=[](uint32_t i) { return base+271-i; };
    for (uint32_t width : {1u,2u,7u,63u,64u,65u,120u}) {
        for (uint32_t start : {0u,1u,62u,63u,64u,65u,128u,271u-width}) {
            Document source{base+271};
            const auto root=key(start+width-1);
            for (uint32_t i=0; i<271; ++i) {
                const auto parent=(i>=start && i<start+width-1) ? root : 0;
                Object item{{key(i),parent,pose(float(i))},"Item",{}, {}, {},{3}};
                item.scriptFields=ScriptFields({{3,1,ObjectReference{key((i*37)%271)}},{3,2,ObjectReference{root}}});
                source.objects.push_back(std::move(item));
            }
            Session session(std::move(source));
            const auto initial=session.document().encode();
            const auto out=session.outlineRevision();
            const auto entity=session.world().find(root);
            session.erase(session.revision(),entity);
            Session::OutlineRange delta{};
            check(!session.world().contains(entity) && session.outlineRange(out,delta) &&
                  delta.first==start && delta.removed==width && !delta.inserted,"Bad contiguous erase hint");
            for (const auto& kept : session.document().objects)
                check(!std::get<ObjectReference>(kept.scriptFields.all()[1].value).id,"Reference was not cleared");
            compareMembership(session,true);
            session.undo(session.revision());
            check(!session.outlineRange(out,delta) && session.outlineRange(out+1,delta) &&
                  delta.first==start && !delta.removed && delta.inserted==width,"Bad undo hint");
            compareMembership(session,true);
            check(initial==session.document().encode(),"Reference undo changed rows");
            session.redo(session.revision());
            compareMembership(session,true);
            // Delete a second, retained target after compaction.
            const auto first=session.world().at(0);
            session.erase(session.revision(),first);
            compareMembership(session,true);
            session.undo(session.revision());
            session.undo(session.revision());
            check(initial==session.document().encode(),"Second restoration shifted a reference");
        }
    }

    Session live(example());
    const auto prior=live.world().find(1);
    auto scale=pose(0);
    scale[0].x=16;
    live.transform(live.revision(),std::array{Transform{1,0,scale}});
    const auto order=live.outlineRevision();
    const auto stamp=live.revision();
    const auto affected=live.world().affected();
    const std::vector<uint32_t> last(affected.begin(),affected.end());
    const auto ptr=live.world().matrices().data();
    const auto before=live.document().encode();
    const auto used=live.historyBytes();
    reject<std::invalid_argument>([&] {
        live.create(stamp,{{0,1,pose(std::numeric_limits<float>::max())},"Overflow"});
    });
    check(live.revision()==stamp && order==live.outlineRevision() && live.historyBytes()==used &&
          std::ranges::equal(live.world().affected(),last) && live.world().contains(prior) &&
          live.world().matrices().data()==ptr && live.document().encode()==before,
          "Overflow damaged published buffers");
    const auto next=live.create(stamp,{{0,1,pose(2)},"Valid"});
    check(next==18 && live.world().matrices().data()==ptr && !live.world().contains(prior),
          "A short append rebuilt the graph or reused a handle");
    compareMembership(live,true);
    const auto revision=live.outlineRevision();
    live.transform(live.revision(),std::array{Transform{next,0,pose(1)}});
    Session::OutlineRange hint{};
    check(live.outlineRange(revision,hint) && hint.first==live.world().find(next).slot &&
          hint.removed==1 && hint.inserted==1,"Missing reparent hint");
    live.rename(live.revision(),live.world().find(next),"Detached");
    check(!live.outlineRange(revision+1,hint),"Rename retained a range hint");
}

void mixedMembership() {
    std::mt19937 engine(43412);
    const auto pick=[&](uint32_t bound) { return uint32_t(engine()%bound); };
    Session live(Document{ObjectId{1}<<63});
    for (uint32_t iteration=0; iteration<2048; ++iteration) {
        const auto stamp=live.revision();
        const auto& graph=live.world();
        const auto n=graph.size();
        const auto any=[&] { return graph.at(pick(n)); };
        const auto entity=n ? any() : Entity{};
        const auto which=pick(14);
        if (!n || (n<360 && (n<60 || which<3))) {
            const auto total=1+pick(10);
            const auto attach=n && pick(4)==0 ? graph.id(any()) : 0;
            std::vector<Creation> batch(total);
            for (uint32_t i=0; i<total; ++i) {
                auto& row=batch[i];
                row.object.name="Branch "+std::to_string(iteration);
                row.object.scripts={7};
                row.object.transform.local=pose(float(i));
                if (i+1<total && pick(4)) row.parentIndex=i+1+pick(total-i-1);
                else row.object.transform.parent=attach;
                row.references.push_back({7,1,pick(total)});
                if (n) row.object.scriptFields=ScriptFields({{7,2,ObjectReference{graph.id(any())}}});
            }
            live.createBatch(stamp,std::move(batch));
        } else if (which==3 && n<240) live.duplicate(stamp,entity);
        else if (which==4 && live.canUndo()) live.undo(stamp);
        else if (which==5 && live.canRedo()) live.redo(stamp);
        else if (which==6 || which==7) {
            const auto children=graph.subtree(entity);
            const auto parent=any();
            const auto next=std::ranges::find(children,parent.slot)==children.end() ? graph.id(parent) : 0;
            live.transform(stamp,std::array{Transform{graph.id(entity),next,pose(float(iteration))}});
        } else if (which==8) {
            const auto fields=std::array{ScriptField{7,3,ObjectReference{graph.id(any())}}};
            live.setScriptFields(stamp,entity,7,fields);
        } else if (which==9) {
            std::vector<Transform> roots;
            for (uint32_t i=0; i<n; ++i)
                if (!graph.parent(graph.at(i))) roots.push_back({graph.id(graph.at(i)),0,pose(float(i))});
            live.transform(stamp,roots);
        } else live.erase(stamp,entity);
        const bool changed=live.revision().generation!=stamp.generation;
        if (changed && n) check(!live.world().contains(entity),"Old handle survived a structural edit");
        compareMembership(live,changed);
        if (iteration%64==0) {
            const auto scene=live.document().encode();
            SceneLoad load(live,live.revision());
            load.prepare(scene,{});
            load.commit(live);
            compareMembership(live,true);
        }
    }
}

void patchReplay() {
    Document initial{512};
    for (uint32_t slot=0;slot<512;++slot) {
        const auto id=slot+1;
        initial.objects.push_back({{id,slot%2 ? 0u : 512u,pose(float(slot))},"Item"});
    }
    Session live(initial);
    struct Row {
        ObjectId id,parent;
        std::string label;
        bool camera;
        std::vector<AssetId> scripts;
        bool operator==(const Row&) const = default;
    };
    auto rows=[&] {
        std::vector<Row> result;
        for (const auto& object : live.document().objects)
            result.push_back({object.transform.id,object.transform.parent,object.name,
                              object.camera.has_value(),{object.scripts.begin(),object.scripts.end()}});
        return result;
    };
    std::array<Session::OutlineRange,Session::maxOutlinePatches> out;
    auto since=live.outlineRevision();
    auto observed=rows();
    size_t accepted=0;
    auto verify=[&] {
        const auto current=rows();
        const auto size=live.outlinePatch(since,out);
        if (!size) {
            observed=current;
            since=live.outlineRevision();
            return;
        }
        ++accepted;
        if (*size) check(!live.outlinePatch(since,std::span(out).first(*size-1)),"Short patch output accepted");
        size_t end=0;
        for (size_t i=0;i<*size;++i) {
            const auto part=out[i];
            const auto first=part.first;
            check((i==0 || first>end) && (part.removed || part.inserted) &&
                  first+part.removed<=observed.size() && first+part.inserted<=current.size(),
                  "Overlapping or invalid patch");
            observed.erase(observed.begin()+first,observed.begin()+first+part.removed);
            observed.insert(observed.begin()+first,current.begin()+first,current.begin()+first+part.inserted);
            end=first+part.inserted;
        }
        check(observed==current,"Hierarchy patch lost a change");
        since=live.outlineRevision();
    };
    live.erase(live.revision(),live.world().find(512));
    check(!live.outlinePatch(since,out),"A truncated multi-range erase was visible");
    verify();
    live.undo(live.revision());
    check(!live.outlinePatch(since,out),"A truncated multi-range undo was visible");
    verify();
    live.create(live.revision(),{{},"Temporary"});
    live.undo(live.revision());
    check(live.outlinePatch(since,out)==0,"Creation and deletion should cancel");
    verify();
    for (uint32_t i=0;i<out.size();++i)
        live.rename(live.revision(),live.world().at(2*i),"Expected "+std::to_string(i));
    check(live.outlinePatch(since,out)==out.size(),"Lost a complete log at capacity");
    verify();
    for (uint32_t i=0;i<=out.size();++i)
        live.rename(live.revision(),live.world().at(2*i),"Overflow "+std::to_string(i));
    check(!live.outlinePatch(since,out),"A wrapped history was reported as complete");
    verify();

    // Randomly interleave metadata, structural edits and history commands.
    // Periodically replace the scene with a document using the same IDs.
    std::mt19937 engine(74958);
    auto pick=[&](uint32_t limit) { return uint32_t(engine()%limit); };
    for (uint32_t group=0;group<256;++group) {
        const auto count=1+pick(55);
        for (uint32_t i=0;i<count;++i) {
            const auto r=live.revision();
            const auto& graph=live.world();
            const auto n=graph.size();
            const auto any=[&] { return graph.at(pick(n)); };
            const auto which=pick(11);
            if (n<64 || (which<2 && n<600)) {
                Object item{{0,n && pick(2) ? graph.id(any()) : 0,pose(1)},"Added"};
                live.create(r,std::move(item));
            } else if (which==2 && live.canUndo()) live.undo(r);
            else if (which==3 && live.canRedo()) live.redo(r);
            else if (which==4 && n<400) {
                live.duplicate(r,any());
            } else if (which==5) {
                live.setComponents(r,any(),{},Camera{},{});
            } else if (which==6) {
                live.setScripts(r,any(),std::array<AssetId,1>{1+pick(50)});
            } else if (which==7) {
                std::vector<Transform> changes;
                const auto offset=pick(n-4);
                for (uint32_t j=0;j<4;++j)
                    changes.push_back({graph.id(graph.at(offset+j)),0,pose(float(i))});
                live.transform(r,changes);
            } else if (which==8) {
                live.rename(r,any(),"Change "+std::to_string(group*100+i));
            } else live.erase(r,any());
        }
        verify();
        if (group%32==31) {
            SceneLoad load(live,live.revision());
            load.prepare(initial.encode(),{});
            load.commit(live);
            check(!live.outlinePatch(since,out),"An old patch crossed a document replacement");
            verify();
        }
    }
    check(accepted>=210,"Too few patch groups verified");
    std::cout << accepted << " bounded hierarchy patches agreed with full reads\n";
}

void insertedIds() {
    // Restore in slot order, with holes and IDs near the uint64 limit.
    // A numeric offset alone would bind to the wrong parent and script
    // target. Some of these references also survive outside the branch.
    constexpr auto top=UINT64_MAX;
    Document doc{top-4};
    doc.objects.push_back({{top-8,top-6,pose(3)},"Leaf"});
    doc.objects.push_back({{top-7,0,pose(11)},"Retained"});
    doc.objects.push_back({{10,top-6,pose(5)},"Low ID"});
    doc.objects.push_back({{top-6,top-4,pose(2)},"Joint"});
    doc.objects.push_back({{top-4,0,pose(1)},"Root"});
    for (auto& obj : doc.objects) {
        obj.scripts={44};
        obj.scriptFields=ScriptFields({{44,1,ObjectReference{top-8}},
            {44,2,ObjectReference{top-7}},{44,3,ObjectReference{top-6}},
            {44,4,ObjectReference{10}}});
    }
    Session editor(std::move(doc));
    const auto before=editor.document().encode();
    editor.erase(editor.revision(),editor.world().find(top-4));
    for (unsigned trial=0;trial<8;++trial) {
        check(editor.world().size()==1 && editor.world().find(top-7),"Unrelated row was dropped");
        editor.undo(editor.revision());
        check(editor.document().encode()==before &&
            editor.world().world(editor.world().find(10))==pose(8) &&
            editor.world().world(editor.world().find(top-8))==pose(6),"Wrong ID in restored subtree");
        editor.redo(editor.revision());
    }
    // A forward edge to the last legal ID and a reference in the
    // opposite direction must survive insertion and a fresh generation.
    std::vector<Creation> batch(4);
    for (auto& row : batch) row.object={{0,0,pose(1)},"Part"};
    batch[0].parentIndex=3;
    batch[1].parentIndex=0;
    batch[2].parentIndex=1;
    batch[3].object.scripts={44};
    batch[3].references={{44,2,0}};
    auto verify=[&] {
        auto id=std::get<ObjectReference>(editor.document().objects.back().scriptFields.all().front().value).id;
        check(editor.document().lastId==top && id==top-3 && editor.world().find(top) &&
            editor.world().world(editor.world().find(top-1))==pose(4),"Lost upper ID or forward edge");
    };
    (void)editor.createBatch(editor.revision(),std::move(batch));
    verify();
    editor.undo(editor.revision());
    editor.redo(editor.revision());
    verify();
}

void playVisibility() {
    Session scene(example());
    scene.transform(scene.revision(),std::array{Transform{4,5,pose(2)}});
    const auto editor=scene.world().find(1);
    const auto authored=scene.document().encode();
    const auto dirty=scene.documentState(), history=scene.historyBytes();
    reject([&]{scene.simulate({},nullptr,std::array{VisibilityEdit{editor,false}});});
    scene.enterPlay(scene.revision());
    const auto& graph=scene.world();
    const auto root=graph.find(1), child=graph.find(5), leaf=graph.find(4);
    reject([&]{(void)scene.visible(editor);});
    auto change=[&](Entity item,bool show) { scene.simulate({},nullptr,std::array{VisibilityEdit{item,show}}); };
    change(root,false);
    check(scene.visibilityRevision()==1 && scene.visibilityChanges().size()==5 && !scene.visible(leaf) &&
          scene.localVisible(leaf) && !scene.localVisible(root) && graph.revision()==0,"Hidden root not inherited");
    const auto hidden=scene.snapshot();
    check(!hidden.objects[0].mesh && !hidden.objects[3].mesh && !hidden.objects[4].light &&
          hidden.objects[1].camera && hidden.objects.size()==5,"Hidden geometry or light in frozen scene");
    check(Document::decode(hidden.encode()).objects.size()==5,"Hidden snapshot did not survive serialization");
    const std::vector<uint32_t> published(scene.visibilityChanges().begin(),scene.visibilityChanges().end());
    change(root,false);
    auto restored=[&] {
        check(graph.revision()==0 && scene.visibilityRevision()==1 && !scene.localVisible(root) &&
              scene.localVisible(child) && !scene.visible(leaf) &&
              std::ranges::equal(published,scene.visibilityChanges()),"A failed edit changed visibility or transforms");
        check(std::ranges::all_of(scene.visibilityFlags(),[](uint8_t v){return v<4;}),"Staging bits escaped");
    };
    restored();
    reject([&]{scene.simulate(std::array{TransformEdit{leaf,pose(12),{}}},nullptr,
                              std::array{VisibilityEdit{root,true},VisibilityEdit{root,false}});});
    restored();
    reject([&]{scene.simulate({},nullptr,std::array{VisibilityEdit{root,true},VisibilityEdit{editor,false}});});
    restored();
    reject([&]{scene.simulate(std::array{TransformEdit{root,{},leaf}},nullptr,
                              std::array{VisibilityEdit{root,true},VisibilityEdit{child,false}});});
    restored();
    auto invalid=pose(17);
    invalid[1].y=std::numeric_limits<float>::infinity();
    reject([&]{scene.simulate(std::array{TransformEdit{leaf,pose(8),{}},TransformEdit{root,invalid,{}}},
                              nullptr,std::array{VisibilityEdit{root,true}});});
    restored();
    scene.simulate({},nullptr,std::array{VisibilityEdit{leaf,false},VisibilityEdit{child,false}});
    check(scene.visibilityFlags()[leaf.slot]==(Session::hiddenSelf|Session::hiddenAncestor),
          "Nested local and inherited visibility did not coexist");
    change(root,true);
    check(scene.visible(root) && !scene.visible(child) && !scene.visible(leaf),"A show leaked into hidden children");
    change(child,true);
    check(scene.visible(child) && !scene.visible(leaf) && !scene.localVisible(leaf),"Local hide lost after parent show");
    scene.simulate(std::array{TransformEdit{leaf,pose(9),root}},nullptr,
                   std::array{VisibilityEdit{child,false},VisibilityEdit{leaf,true}});
    check(scene.visible(leaf) && !scene.visible(child) && graph.world(leaf)==pose(9),"Old parent controlled visibility");
    scene.simulate(std::array{TransformEdit{leaf,{},child}});
    check(!scene.visible(leaf) && scene.localVisible(leaf),"Reparent missed hidden ancestor");
    scene.simulate(std::array{TransformEdit{leaf,{},Entity{}}});
    check(scene.visible(leaf),"Detaching preserved hidden ancestor");
    scene.leavePlay(scene.revision());
    check(scene.visibilityRevision()==0 && scene.visibilityChanges().empty() && scene.visible(editor) &&
          scene.documentState()==dirty && scene.historyBytes()==history && scene.document().encode()==authored,
          "Play contaminated editing");
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    check(scene.document().encode()==authored,"Visibility contaminated undo history");
    scene.enterPlay(scene.revision());
    check(scene.visible(scene.world().find(5)) && scene.visibilityRevision()==0,"Hidden state leaked across play");
    scene.leavePlay(scene.revision());
}

void visibilityStress() {
    // Slots are in reverse dependency order. A naive ancestor walk for
    // every edit would have to visit billions of links here.
    constexpr uint32_t count=65'536;
    Document chain{count};
    chain.objects.reserve(count);
    for (uint32_t i=count;i;--i) chain.objects.push_back({{i,i-1},"Link"});
    Session scene(std::move(chain));
    scene.enterPlay(scene.revision());
    const auto& graph=scene.world();
    std::vector<VisibilityEdit> changes;
    changes.reserve(count);
    for (uint32_t i=0;i<count;++i) changes.push_back({graph.at(i),false});
    for (int pass=0;pass<4;++pass) {
        const bool show=pass%2!=0;
        for (auto& edit:changes) edit.visible=show;
        scene.simulate({},nullptr,changes);
        check(scene.visibilityChanges().size()==count && scene.visible(graph.at(0))==show,
              "Incomplete propagation on a deep hierarchy");
        for (uint32_t i=0;i<count;++i) check(scene.visibilityFlags()[i]==(show ? 0 : (i+1==count ? 1 : 3)),
                                             "Lost nested visibility flag");
        std::ranges::reverse(changes);
    }
    scene.leavePlay(scene.revision());

    constexpr uint32_t width=257;
    std::mt19937 random(140227);
    Document branches{width};
    std::array<uint32_t,width+1> parents{};
    std::array<bool,width+1> hidden{};
    for (uint32_t i=1;i<=width;++i) {
        parents[i]=uint32_t(random()%i);
        branches.objects.push_back({{i,parents[i]},"Limb"});
    }
    std::shuffle(branches.objects.begin(),branches.objects.end(),random);
    Session mixed(std::move(branches));
    mixed.enterPlay(mixed.revision());
    std::array<uint32_t,width> order{};
    for (uint32_t i=0;i<width;++i) order[i]=i+1;
    const auto find=[&](uint32_t id){return mixed.world().find(id);};
    for (uint32_t pass=0;pass<512;++pass) {
        std::shuffle(order.begin(),order.end(),random);
        changes.clear();
        uint32_t edits=uint32_t(random()%41);
        for (uint32_t i=0;i<edits;++i) {
            uint32_t id=order[i];
            hidden[id]=(random()%2)!=0;
            changes.push_back({find(id),!hidden[id]});
        }
        uint32_t id=order.back();
        parents[id]=uint32_t(random()%id);
        mixed.simulate(std::array{TransformEdit{find(id),{},parents[id] ? find(parents[id]) : Entity{}}},
                       nullptr,changes);
        for (uint32_t i=1;i<=width;++i) {
            bool inherited=false;
            for (auto p=parents[i];p;p=parents[p]) inherited|=hidden[p];
            check(mixed.visibilityFlags()[find(i).slot]==uint8_t(hidden[i]+2*inherited),
                  "Visibility differs from independent parent walk");
        }
    }
    mixed.leavePlay(mixed.revision());
}

void budget() {
    constexpr size_t limit = 2*sizeof(Transform);
    Session scene(example(),limit);
    const auto initial = scene.revision();
    reject([&] { scene.erase(initial,scene.world().find(1)); });
    check(!scene.canUndo() && scene.revision() == initial,"Over-budget edit partially committed");
    for (int i = 0; i < 1000; ++i) {
        scene.transform(scene.revision(),std::array{Transform{1,0,pose(float(i))}});
        check(scene.historyBytes() <= limit,"History grew beyond budget");
    }
    scene.undo(scene.revision());
    check(!scene.canUndo() && scene.world().world(scene.world().find(1)) == pose(998),"History evicted wrong action");
    Session bounded(example());
    for (int i = 0; i < 136; ++i) bounded.transform(bounded.revision(),std::array{Transform{1,0,pose(float(i))}});
    size_t undone{};
    while (bounded.canUndo()) { bounded.undo(bounded.revision()); ++undone; }
    check(undone == 128 && bounded.world().world(bounded.world().find(1)) == pose(7),"Unbounded history count");
}
} // namespace

int main() {
    try {
        commands();
        catalogTransactions();
        fileTransactions();
        creationBatches();
        scatteredHistory();
        interleavedReferences();
        rangeHistory();
        mixedMembership();
        patchReplay();
        mountedEdit();
        copiesAndComponents();
        isolation();
        playFork();
        playOrder();
        playVisibility();
        visibilityStress();
        scriptCompatibility();
        renameHistory();
        editorVersions();
        insertedIds();
        budget();
        std::cout << "Revision checks, subtree history, branching, 128 play sessions and undo budgets passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
