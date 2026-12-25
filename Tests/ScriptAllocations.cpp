#include <Interop/ScriptWorld.hpp>
#include <Interop/TickProfiler.hpp>
#include <Scene/VisualBoundsIndex.hpp>
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace cosmic;
using namespace cosmic::scene;
constexpr uint32_t groups = 1024, width = 8, frames = 60;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// Fail each successive C++ allocation on the owner thread, then retry
// the same command against the same revision. Includes the point where
// the replacement graph is ready but the object array still has to grow.
template<class Edit>
size_t checkRecovery(Session& scene, Edit edit, bool structural = true) {
    const auto revision = scene.revision();
    const auto selection = scene.selection();
    const auto history = scene.historyBytes();
    const auto undo = scene.canUndo(), redo = scene.canRedo();
    const auto handle = scene.world().find(2);
    const auto encoded = scene.document().encode();
    const auto content = scene.documentState();
    const auto migrations = scene.scriptMigration();
    for (size_t n = 0; n < 512; ++n) {
        try {
            failAfter = n;
            edit(revision);
            failAfter = SIZE_MAX;
        } catch (const std::bad_alloc&) {
            failAfter = SIZE_MAX;
            check(scene.revision() == revision && scene.selection() == selection &&
                  scene.historyBytes() == history && scene.canUndo() == undo && scene.canRedo() == redo &&
                  scene.world().contains(handle) && scene.document().encode() == encoded &&
                  scene.documentState()==content && scene.scriptMigration()==migrations,
                  "Allocation failure changed an edit, its history or its live world");
            continue;
        }
        check(n && scene.revision().edit == revision.edit+1 && scene.world().contains(handle) != structural,
              "Edit did not recover after allocation failure");
        return n;
    }
    throw std::runtime_error("Structural edit never recovered");
}

// Contiguous undo of a creation removes only rows already in storage.
// Check every allocation, including small ones in checked-iterator builds.
void undoWithoutAllocation(Session& scene) {
    const auto revision=scene.revision();
    const auto handle=scene.world().find(2);
    const auto count=allocations.load();
    watching=true;
    scene.undo(revision);
    watching=false;
    check(allocations.load()==count,"Contiguous removal allocated during undo");
    check(scene.revision().edit==revision.edit+1 && !scene.world().contains(handle) && scene.canRedo(),
          "Undo retained a generation or lost the redo branch");
}

void boundsAllocations() {
    constexpr uint32_t count=8192;
    Document doc{count};
    for (uint32_t i=1; i<=count; ++i)
        doc.objects.push_back({{i,i/2},"Branch",Mesh{12,{22}}});
    Session scene(std::move(doc));
    const auto root=scene.world().find(1);
    Bounds box{glm::vec3(-1),glm::vec3(1)};
    uint32_t calls=0;
    const auto resolve=[&](AssetId) { ++calls; return &box; };
    const auto start=allocations.load();
    watching=true;
    uint32_t measured=0;
    for (uint32_t trial=0; trial<16; ++trial)
        measured+=measureVisuals(scene,root,true,glm::mat4(1),resolve).meshes;
    watching=false;
    check(allocations.load()==start && calls==16 && measured==count*16,"Heap allocation or excess lookups during bounds read");
    std::cout << measured << " mesh instances measured without allocation in " << calls << " queries\n";
    VisualBoundsIndex index;
    (void)index.measure(scene,root,true,glm::mat4(1),1,resolve);
    (void)index.measure(scene,root,true,glm::mat4(1),1,resolve);
    const auto capacity=index.reservedBytes();
    const auto before=allocations.load();
    watching=true;
    for (int i=0;i<16;++i) {
        auto frame=glm::mat4(1);
        frame[3].x=float(i);
        measured+=index.measure(scene,root,true,frame,1,resolve).meshes;
    }
    watching=false;
    check(allocations.load()==before && measured==count*32 && capacity>0 && index.reservedBytes()==capacity,
          "Indexed branch changed its storage during a read");
    auto move=glm::mat4(1);
    move[3].x=71;
    scene.transform(scene.revision(),std::array{Transform{count,count/2,move}});
    const auto after=allocations.load();
    watching=true;
    index.follow(scene);
    const auto updated=index.measure(scene,root,true,glm::mat4(1),1,resolve);
    watching=false;
    check(allocations.load()==after && updated.box.upper.x==72 && index.reservedBytes()==capacity,
          "Refit allocated or lost a moved child");
}

void migrationFailures() {
    Document source{2};
    source.objects.push_back({{1,0},"Controller",{},{},{},{100},
                              ScriptFields({{100,1,std::string(512,'t')},{100,2,7}})});
    source.objects.push_back({{2,0},"Fixture"});
    Session scene(std::move(source));
    const auto first=scene.world().find(1);
    scene.setScriptFields(scene.revision(),first,100,
                          std::array{ScriptField{100,1,std::string(500,'y')},ScriptField{100,2,9}});
    scene.setScripts(scene.revision(),first,{});
    scene.undo(scene.revision());
    using K=ScriptRule::Kind;
    const std::array rules{ScriptRule{100},ScriptRule{100,1,K::Text,0,0,3},
                           ScriptRule{100,2,K::Float,-10,10},ScriptRule{100,2,K::Integer,0,0,2},
                           ScriptRule{100,3,K::Text}};
    const auto failures=checkRecovery(scene,[&](Revision r){scene.refreshScripts(r,rules);},false);
    check(scene.scriptMigration().fields==2 && scene.scriptMigration().historyValues==6 &&
          scene.canUndo() && scene.canRedo(),"Migration partially updated history after allocation failure");
    scene.redo(scene.revision());
    scene.undo(scene.revision());
    scene.undo(scene.revision());
    const auto values=scene.document().objects[0].scriptFields.all();
    check(values.size()==2 && std::get<float>(values[0].value)==7 && values[1].id==3 &&
          std::get<std::string>(values[1].value)==std::string(512,'t'),"Migration history was damaged");
    std::cout << "Migration recovered after " << failures << " injected allocation failures\n";
}

void playFailures() {
    constexpr uint32_t count=4097;
    Document source{count};
    source.objects.reserve(count);
    for (uint32_t i=1;i<=count;++i)
        source.objects.push_back({{i,i/2},"Play test"});
    std::ranges::reverse(source.objects);
    Session scene(std::move(source));
    scene.createBatch(scene.revision(),std::vector<Creation>(31));
    const auto old=scene.world().find(2);
    const auto failures=checkRecovery(scene,[&](Revision r){scene.enterPlay(r);});
    check(scene.playing() && !scene.world().contains(old),"Play did not isolate handles after recovery");
    const auto root=scene.world().find(1);
    auto pose=glm::mat4(1);
    pose[3].x=83;
    const auto before=allocations.load();
    watching=true;
    scene.simulate(std::array{TransformEdit{root,pose,{}}},nullptr,std::array{VisibilityEdit{root,false}});
    const auto last=scene.world().find(count);
    check(!scene.visible(last) && scene.visibilityChanges().size()==count,"Visibility fork lost a descendant");
    for (uint32_t i=0;i<256;++i) {
        bool on=i%2==0;
        scene.simulate({},nullptr,std::array{VisibilityEdit{last,on},VisibilityEdit{root,on}});
        check(scene.visible(last)==on && scene.visibilityChanges().size()==count,"Visibility walk lost a branch");
    }
    const auto moved=scene.world().world(scene.world().find(2))[3].x;
    scene.leavePlay(scene.revision());
    watching=false;
    check(allocations.load()==before && moved==83 && scene.world().world(old)[3].x==0,
          "Play scratch was missing or leaked into the editor");
    check(scene.visibilityFlags().empty() && scene.visible(old),"Display state survived stop");
    undoWithoutAllocation(scene);
    scene.redo(scene.revision());
    undoWithoutAllocation(scene);
    std::cout << "Play recovered after " << failures << " injected allocation failures\n";
}

// Walk every allocation from planning to the first managed callback. An
// expanded graph can exist before all of its binding buffers are ready.
// A host must be able to retry on the same document without sending Stop
// to scripts which never saw Start.
void pooledLaunch() {
    struct Probe {
        uint32_t starts{},ticks{},stops{};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& probe=*static_cast<Probe*>(context);
            if (call->phase==0) {
                failAfter=SIZE_MAX;
                ++probe.starts;
                if (!call->spawns || call->spawns->count!=65 || call->bindingCount!=130 ||
                    call->rowCount!=195 || call->fieldCount!=65) return 1;
                for (uint32_t i=0;i<65;++i) {
                    const auto& entry=call->spawns->entries[i];
                    const auto target=call->fields[i].value.reference.row;
                    if (entry.prototype!=1 || entry.ordinal!=i || entry.rootRow!=2*i ||
                        target!=130+i || call->spawns->membership[target]!=i ||
                        call->spawns->membership[2*i]!=i || call->spawns->membership[2*i+1]!=i ||
                        call->rows[target].id!=3*i+3 || call->visibility[target].hidden!=COSMIC_HIDDEN_ANCESTOR)
                        return 1;
                }
                return 0;
            }
            if (call->spawns) return 1;
            if (call->phase==2) { ++probe.stops; return 0; }
            if (call->phase!=1) return 1;
            ++probe.ticks;
            for (uint32_t i=0;i<65;++i) {
                call->visibility[2*i].localVisible=uint8_t((probe.ticks+i)&1u);
                call->rows[2*i].local.m[12]=float(probe.ticks+i);
            }
            return 0;
        }
    };
    Document doc{3};
    Object root{{1},"Pool"};
    root.scripts.push_back(43);
    root.scriptFields=ScriptFields({{43,1,ObjectReference{3}}});
    Object child{{2,1},"Child"};
    child.scripts.push_back(44);
    doc.objects.push_back({{3,2},"Linked"});
    doc.objects.push_back(std::move(child));
    doc.objects.push_back(std::move(root));
    Session scene(std::move(doc));
    const auto encoded=scene.document().encode();
    const auto handle=scene.world().find(2);
    const auto stamp=scene.documentState();
    const std::array rules{CosmicPoolRule{43,65,0}};
    size_t rolledBack=0;
    for (size_t n=0;n<2048;++n) {
        Probe probe;
        const auto revision=scene.revision();
        try {
            failAfter=n;
            managed::ScriptWorld play(scene,&Probe::batch,&probe,1,nullptr,rules);
            play.start();
            const auto prior=allocations.load();
            watching=true;
            for (uint32_t tick=1;tick<=256;++tick) {
                play.fixedUpdate({tick,tick/120.,1./120.},{});
                const auto last=scene.world().find(195);
                check(scene.visible(last)==bool(tick&1u) &&
                      scene.world().world(last)[3].x==float(tick+64),"Pool update lost a child");
            }
            watching=false;
            play.stop();
            check(prior==allocations.load() && probe.starts==1 && probe.stops==1 && probe.ticks==256 &&
                  rolledBack>0 && !scene.playing() && scene.world().contains(handle) &&
                  scene.documentState()==stamp && scene.document().encode()==encoded,
                  "Pool recovery allocated or leaked a branch");
            std::cout << "Pooled scripts recovered after " << n << " allocation failures including "
                      << rolledBack << " after expansion. Native tick allocations=0\n";
            return;
        } catch (const std::bad_alloc&) {
            failAfter=SIZE_MAX;
            watching=false;
            if (scene.revision()!=revision) ++rolledBack;
            check(!probe.starts && !probe.stops && !scene.playing() && scene.world().contains(handle) &&
                  scene.document().encode()==encoded && scene.documentState()==stamp,
                  "Failed pool launch called a script or modified the authored scene");
        }
    }
    throw std::runtime_error("Pool launch never recovered");
}

void catalogAllocations() {
    auto assets=[](bool add) {
        std::vector<Asset> entries{{AssetKind::Mesh,6,"Screen","monitor",1},
                                   {AssetKind::Material,7,"LCD","lcd"}};
        if (add) entries.push_back({AssetKind::Mesh,5,"Panel","panel",1});
        return AssetCatalog::fromEntries(std::move(entries));
    };
    Document doc{65'536};
    const Mesh mesh{6,{7}};
    doc.objects.reserve(doc.lastId);
    for (ObjectId i=1; i<=doc.lastId; ++i) doc.objects.push_back({{i},"Screen",mesh});
    Session scene(std::move(doc));
    scene.setCatalog(scene.revision(),assets(false));
    scene.erase(scene.revision(),scene.world().find(1));
    const CatalogChange change(scene.shareCatalog(),assets(true));
    bool published=false;
    const std::function<void()> publish=[&]{ published=true; };
    const auto count=allocations.load();
    watching=true;
    scene.installCatalog(scene.revision(),change,publish);
    watching=false;
    check(allocations.load()==count && published && change.preservesBindings(),"Catalog commit allocated");
    scene.undo(scene.revision());
    check(scene.document().objects.size()==65'536 && scene.catalog()->find(AssetKind::Mesh,5),
          "Installing an asset damaged history");
    std::cout << "Prepared catalog commit over 65536 retained objects allocated zero bytes\n";
}

void sharedAllocations() {
    // Keep the reassignment payload itself above the checked-iterator
    // build's 64-byte injection threshold, including a subrange copy.
    AssetIds ids={5,4,1,6,9,10,12,22,18,16,19,3};
    ids.reserve(16);
    const auto previous=allocations.load();
    watching=true;
    std::array<AssetIds,1024> aliases;
    aliases.fill(ids);
    watching=false;
    check(allocations.load()==previous && aliases.back().data()==ids.data(),"Asset list copies allocated");
    const auto stable=ids.data();
    auto fail=[&](auto change) {
        bool denied=false;
        try {
            failAfter=0;
            change();
        } catch (const std::bad_alloc&) {
            denied=true;
        }
        failAfter=SIZE_MAX;
        check(denied && ids.size()==12 && ids.front()==5 && ids.back()==3 && ids.capacity()==16 &&
              ids.data()==stable && aliases.front()==ids,"Failed allocation did not preserve the asset list");
    };
    fail([&]{ids.push_back(42);});
    fail([&]{ids.assign(ids.begin()+1,ids.end());});
    fail([&]{ids.reserve(32);});
    ids.push_back(42);
    check(ids.back()==42 && ids.size()==13 && aliases.back().size()==12 && ids.data()!=stable,
          "Asset list copy did not isolate an append");
    std::cout << "1,024 asset list copies without allocations and three rejected writes recovered\n";
}

void groupFailures() {
    size_t failures{};
    for (const bool grow : {false,true}) {
        Document source{2};
        source.objects.push_back({{2,1},"Detailed part",Mesh{12,{22}}});
        source.objects.push_back({{1,0},"Old parent"});
        Session scene(std::move(source));
        if (grow) scene.createBatch(scene.revision(),std::vector<Creation>(64));
        const auto first=scene.document().lastId;
        const auto* materials=scene.document().objects[0].mesh->materials.data();
        const auto group=[&](Revision revision) {
            const std::array members{scene.world().find(2)};
            const auto body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));
            scene.group(revision,members,std::string(160,'g'),{},body);
        };
        failures+=checkRecovery(scene,group);
        check(scene.selection()==first+1 && scene.bodyCount()==1,"Group consumed IDs during allocation failure");
        const auto encoded=scene.document().encode();
        undoWithoutAllocation(scene);
        check(scene.bodyCount()==0 && scene.document().objects[0].transform.parent==1,
              "Group undo lost the original parent");
        failures+=checkRecovery(scene,[&](Revision revision) {scene.redo(revision);});
        check(scene.document().encode()==encoded && scene.document().objects[0].mesh->materials.data()==materials,
              "Group recovery moved retained material storage or changed an object");
    }
    std::cout << failures << " injected group failures recovered, no heap allocations on undo\n";
}

void structuralFailures() {
    Object part{{},std::string(160,'x'),Mesh{12,std::vector<AssetId>(16,13)}};
    for (AssetId id = 1; id <= 16; ++id) part.scripts.push_back(id);
    part.scriptFields = ScriptFields({{1,1,std::string(512,'t')},{2,2,ObjectReference{3}},{2,3,ObjectReference{1}}});
    Document source{4};
    source.objects.resize(4,part);
    for (size_t i = 0; i < source.objects.size(); ++i) source.objects[i].transform.id = i+1;
    source.objects[2].transform.parent = 1; // Removing 1 moves both retained rows.
    Session scene(std::move(source));
    const auto& retained = scene.document().objects[1];
    if (!retained.mesh) throw std::runtime_error("Missing mesh in test fixture");
    const auto* materials = retained.mesh->materials.data();
    const auto* scripts = retained.scripts.data();
    auto verifyRetained = [&] {
        const auto& row = scene.document().objects.at(scene.world().find(2).slot);
        check(row.transform.id == 2 && row.mesh && row.mesh->materials.data() == materials &&
              row.scripts.data() == scripts,"Structural edit copied unchanged component storage");
    };
    scene.select(scene.revision(),scene.world().find(3));
    const auto original = scene.document().encode();
    auto failures = checkRecovery(scene,[&](Revision r) { scene.erase(r,scene.world().find(1)); });
    verifyRetained();
    const auto cleared = scene.document().objects[0].scriptFields.forScript(2);
    check(cleared.size() == 2 && !std::get<ObjectReference>(cleared[0].value).id &&
          !std::get<ObjectReference>(cleared[1].value).id,"Failed to clear references on recovered erase");
    failures += checkRecovery(scene,[&](Revision r) { scene.undo(r); });
    verifyRetained();
    check(scene.canRedo() && scene.selection() == 3 && scene.document().encode() == original,
          "Recovery did not restore the deleted subtree");

    std::vector<Creation> added(8,Creation{part,{}});
    added.front().parentIndex = 7;
    added.front().references.push_back({2,4,7});
    added.back().references.push_back({2,4,0});
    added.back().object.transform.parent = 2;
    failures += checkRecovery(scene,[&](Revision r) { scene.createBatch(r,added); });
    verifyRetained();
    check(!scene.canRedo() && scene.selection() == 5 && scene.document().lastId == 12,
          "Retry lost the branch or consumed extra IDs");
    const auto created = scene.document().encode();
    undoWithoutAllocation(scene);
    verifyRetained();
    failures += checkRecovery(scene,[&](Revision r) { scene.redo(r); });
    verifyRetained();
    check(scene.document().encode() == created,"Retried redo differed from the original creation");
    failures += checkRecovery(scene,[&](Revision r) { (void)scene.duplicate(r,scene.world().find(12)); });
    verifyRetained();
    undoWithoutAllocation(scene);
    verifyRetained();
    // Undo keeps the high water mark for both IDs issued to the duplicate.
    auto expected = Document::decode(created);
    expected.lastId += 2;
    check(scene.document().encode() == expected.encode(),"Undo reused an ID or changed the source objects");
    const std::array updates{ScriptField{2,2,ObjectReference{4}},ScriptField{2,3,std::string(1024,'z')}};
    failures += checkRecovery(scene,[&](Revision r) {
        scene.setScriptFields(r,scene.world().find(2),2,updates);
    },false);
    // Field-only history keeps immutable blocks. No new storage is
    // needed in either direction, including changes to multiple scripts.
    watching = true;
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    scene.undo(scene.revision());
    watching = false;
    check(allocations == 0,"Field history allocated during replay");
    check(scene.document().encode() == expected.encode(),"Failed to restore field block after allocation failures");
    const std::array changes{
        ScriptFieldEdit{scene.world().find(2),2,updates},
        ScriptFieldEdit{scene.world().find(3),2,updates},
        ScriptFieldEdit{scene.world().find(3),1,{}},
        ScriptFieldEdit{scene.world().find(1),2,updates}
    };
    failures += checkRecovery(scene,[&](Revision r) { scene.setScriptFieldsBatch(r,changes); },false);
    verifyRetained();
    watching = true;
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    scene.undo(scene.revision());
    watching = false;
    verifyRetained();
    check(allocations == 0 && scene.document().encode() == expected.encode(),"Batch field history failed");
    const std::array<uint32_t,2> reset{1,4};
    const std::array patches{
        ScriptFieldPatch{scene.world().find(3),2,updates,reset},
        ScriptFieldPatch{scene.world().find(3),1,{},reset},
        ScriptFieldPatch{scene.world().find(1),2,updates,{}}
    };
    failures += checkRecovery(scene,[&](Revision r) { scene.patchScriptFieldsBatch(r,patches); },false);
    verifyRetained();
    watching = true;
    scene.undo(scene.revision());
    scene.redo(scene.revision());
    scene.undo(scene.revision());
    watching = false;
    verifyRetained();
    check(allocations == 0 && scene.document().encode() == expected.encode(),"Partial field history failed");
    // Keep exercising graph allocation, mask growth and object vector
    // relocation even when smaller insertions fit in reserved storage.
    std::vector<Creation> grow(96);
    for (auto& row : grow) row.object.transform.parent=2;
    failures += checkRecovery(scene,[&](Revision r) { scene.createBatch(r,grow); });
    verifyRetained();
    undoWithoutAllocation(scene);
    verifyRetained();
    expected.lastId+=grow.size();
    check(scene.document().encode()==expected.encode(),"Growth retry damaged the starting rows");
    failures += checkRecovery(scene,[&](Revision r) { scene.erase(r,scene.world().find(3)); });
    verifyRetained();
    failures += checkRecovery(scene,[&](Revision r) { scene.undo(r); });
    verifyRetained();
    check(scene.document().encode()==expected.encode(),"Middle insertion failed to recover references");
    std::cout << failures << " injected C++ allocation failures recovered during structural and field edits\n";
}

struct Driver {
    uint64_t generation{}, ticks{}, starts{}, stops{};
    bool linked{};
    std::array<uint32_t,groups> targets{};
};

int32_t dispatch(void* context, const CosmicCall* call) {
    auto& test = *static_cast<Driver*>(context);
    if (call->version != COSMIC_SCRIPT_VERSION || call->rowCount != (test.linked ? 2*groups+1 : groups) ||
        call->bindingCount != groups || !call->generation) return 1;
    // All callback rows must be initialized before the very first call.
    // The two kinds of row may both be overwritten by the callback.
    if (call->phase == 0) {
        for (uint32_t i=0;i<call->rowCount;++i) {
            for (uint32_t j=0;j<16;++j) {
                const auto expected=j%5==0 ? 1.f : 0.f;
                if (call->rows[i].local.m[j]!=expected || call->rows[i].world.m[j]!=expected) return 1;
            }
        }
        ++test.starts;
        test.generation = call->generation;
        if (call->fieldCount != (test.linked ? groups*2 : 0)) return 1;
        for (uint32_t i = 0; test.linked && i < groups; ++i) {
            const auto leaf = call->fields[2*i].value.reference;
            const auto shared = call->fields[2*i+1].value.reference;
            if (call->bindings[i].fieldCount != 2 || leaf.id != (i+1)*width ||
                leaf.row < groups || leaf.row >= call->rowCount || call->rows[leaf.row].id != leaf.id ||
                shared.id != groups*width+1 || shared.row != call->fields[1].value.reference.row) return 1;
            test.targets[i] = leaf.row;
        }
        return call->tick == 0 ? 0 : 1;
    }
    if (test.generation != call->generation || call->fields || call->fieldCount) return 1;
    for (uint32_t i=0;i<call->rowCount;++i)
        if (!call->rows[i].id || call->rows[i].world.m[15]!=1 || call->rows[i].local.m[15]!=1) return 1;
    if (call->phase == 2) {
        ++test.stops;
        return 0;
    }
    if (call->phase != 1 || call->tick != ++test.ticks || call->input.horizontal != 1) return 1;
    const auto& journal = call->journal;
    if (test.linked) {
        if (!journal.write || journal.write(journal.context,0,COSMIC_LOG_FIXED,COSMIC_LOG_INFO,"step",4,0)) return 1;
    } else if (journal.write || journal.context) return 1;
    for (uint32_t i = 0; i < groups; ++i) {
        const auto& binding = call->bindings[i];
        auto& row = call->rows[i];
        if (binding.row != i || binding.script != 43 || row.id != i*width+1) return 1;
        if (test.linked) {
            auto& target = call->rows[test.targets[i]];
            if (target.world.m[12] != row.world.m[12] || target.local.m[12] != 0) return 1;
            target.local.m[12] = -1234; // A read-only edit must never commit.
            target.local.m[15] = 0;
            target.id = 0;
        }
        row.id=0;
        row.world.m[15]=0;
        // Cycle through a dense edit, a partially moving world, a small
        // change and an unchanged tick. All paths must stay allocation-free.
        const auto phase = call->tick%4;
        if (phase == 1 || (phase == 2 && i%2 == 0) || (phase == 3 && !i))
            row.local.m[12] += 1;
    }
    return 0;
}

void ringStorage() {
    struct Budget final : std::pmr::memory_resource {
        bool allow{};
        size_t requests{},released{},held{};
        void* do_allocate(size_t size,size_t alignment) override {
            ++requests;
            if (!allow || held) throw std::bad_alloc();
            auto* p=std::pmr::new_delete_resource()->allocate(size,alignment);
            held=size;
            return p;
        }
        void do_deallocate(void* p,size_t size,size_t alignment) override {
            ++released;
            held-=size;
            std::pmr::new_delete_resource()->deallocate(p,size,alignment);
        }
        bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this==&other; }
    } memory;
    {
        managed::TickProfiler profile(&memory);
        check(!memory.requests && !memory.held && !profile.begin(),"Inactive profiler allocated");
        bool rejected=false;
        try { profile.configure(0,COSMIC_PROFILE_PHASES,1); }
        catch (const std::bad_alloc&) { rejected=true; }
        check(rejected && memory.requests==1 && !memory.held && !profile.begin() && !profile.read(0,{}).version,
              "Rejected sample storage changed settings");
        memory.allow=true;
        profile.configure(0,COSMIC_PROFILE_PHASES,0);
        check(memory.requests==2 && memory.held==sizeof(CosmicTickSample)*COSMIC_PROFILE_HISTORY,
              "Expected a single, bounded allocation for the sample ring");
        memory.allow=false;
        for (size_t i=0;i<COSMIC_PROFILE_HISTORY+7;++i) profile.begin()->tick=i+1;
        profile.configure(1,COSMIC_PROFILE_OFF,0);
        std::array<CosmicTickSample,8> records;
        auto page=profile.read(COSMIC_PROFILE_HISTORY-2,records);
        check(!profile.begin() && page.count==records.size() && records.front().tick==COSMIC_PROFILE_HISTORY-1 &&
              records.back().tick==COSMIC_PROFILE_HISTORY+6 && !memory.released,"Paused profile lost its samples");
        profile.configure(2,COSMIC_PROFILE_SCRIPTS,1);
        check(!profile.read(0,records).count && memory.requests==2,"Re-enabling profiling should reuse the ring");
        profile.configure(3,COSMIC_PROFILE_OFF,1);
        check(!memory.held && memory.released==1 && memory.requests==2,"Clear allocated or failed to release memory");
        memory.allow=true;
        profile.configure(4,COSMIC_PROFILE_PHASES,0);
        memory.allow=false;
        profile.reset();
        check(!memory.held && memory.released==2 && memory.requests==3 && !profile.begin(),
              "Reset allocated or retained the ring");
        memory.allow=true;
        profile.configure(6,COSMIC_PROFILE_PHASES,0);
        memory.allow=false;
    }
    check(!memory.held && memory.requests==4 && memory.released==3,"Profiler destroyed with storage outstanding");
    std::cout << "Profiler survived rejection, wrap, reuse, clear, reset and destruction under the exact byte budget\n";
}

void committedTick() {
    enum class Mode { Accept, RejectStart, RejectStop, BadTick, BadPose, BadObserver };
    struct Probe {
        Session& scene;
        Mode mode;
        uint64_t generation{};
        uint32_t notices{};
        bool valid{true};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& probe=*static_cast<Probe*>(context);
            if (call->phase==0) {
                probe.generation=call->generation;
                return probe.mode==Mode::RejectStart ? COSMIC_NOTIFY_COMMIT : 0;
            }
            if (call->phase==2) return probe.mode==Mode::RejectStop ? COSMIC_NOTIFY_COMMIT : 0;
            if (call->phase==COSMIC_COMMITTED) {
                const auto& graph=probe.scene.world();
                const auto value=graph.world(graph.find(2))[3].x;
                const auto tick=++probe.notices;
                probe.valid &= call->generation==probe.generation && call->version==COSMIC_SCRIPT_VERSION &&
                    call->tick==tick && call->delta==1./120 && call->seconds==tick/120. &&
                    !call->rowCount && !call->bindingCount && !call->rows && !call->bindings &&
                    !call->fields && !call->fieldCount && !call->bodies && !call->bodyCount && !call->physics && !call->updates &&
                    !call->held && !call->pressed && !call->released && !call->journal.context && !call->journal.write &&
                    value==(tick==1 ? 0.f : 17.f);
                return probe.mode==Mode::BadObserver ? 1 : 0;
            }
            if (call->phase!=1 || call->rowCount!=2 || call->rows[0].id!=1 || call->rows[1].id!=2) return 1;
            if (call->tick==1) return COSMIC_NOTIFY_COMMIT; // No edits.
            call->rows[0].local.m[12]=17;
            if (probe.mode==Mode::BadPose) call->rows[1].local.m[15]=0;
            if (probe.mode==Mode::BadTick) return 1;
            return call->tick==2 ? COSMIC_NOTIFY_COMMIT : 0;
        }
    };
    for (auto mode : {Mode::Accept,Mode::RejectStart,Mode::RejectStop,Mode::BadTick,Mode::BadPose,Mode::BadObserver}) {
        Document source{2};
        source.objects.push_back({{2,1},"Child",{}, {}, {},{43}});
        source.objects.push_back({{1},"Parent",{}, {}, {},{43}});
        Session scene(std::move(source));
        Probe probe{scene,mode};
        managed::ScriptWorld play(scene,&Probe::batch,&probe,1);
        bool failed=false;
        try {
            play.start();
            const auto prior=allocations.load();
            watching=mode==Mode::Accept;
            for (uint32_t i=1;i<=3;++i) play.fixedUpdate({i,i/120.,1./120},{});
            watching=false;
            if (mode==Mode::Accept) check(allocations.load()==prior,"A commit notification allocated");
            play.stop();
        } catch (const std::exception&) {
            watching=false;
            failed=true;
            if (scene.playing()) {
                check(scene.world().world(scene.world().find(1))[3].x==0,"A rejected batch partly committed");
                play.stop();
            }
        }
        const auto expected=mode==Mode::RejectStart ? 0u : (mode==Mode::Accept || mode==Mode::RejectStop) ? 2u : 1u;
        check(!scene.playing() && probe.valid && failed==(mode!=Mode::Accept) && probe.notices==expected,
              "Post-commit phase broke the dispatch contract");
    }
    std::cout << "Post-commit callbacks followed successful ticks only, without allocation or writable rows\n";
}

// Make document slots, body slots, script bindings and referenced rows
// deliberately different. Touch both sides of word boundaries and verify
// the full pre-tick read view as well as what actually got committed.
void trackedRows() {
    enum class Mode { Accept, Decline, BadOffer, BadPointer, BadRows, BadFlag, BadTail, BadPose, BadVisibility, WrongOwner, Failed };
    struct Probe {
        Session& scene;
        Mode mode;
        uint32_t notices{};
        bool valid{true};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& probe=*static_cast<Probe*>(context);
            auto* changes=call->updates;
            if (call->phase==COSMIC_COMMITTED) {
                ++probe.notices;
                probe.valid &= !changes && !call->rows && !call->visibility;
                return 0;
            }
            const auto& graph=probe.scene.world();
            if (call->rowCount!=131 || call->bindingCount!=3 || !call->rows) return 1;
            for (uint32_t row=0; row<131; ++row) {
                const auto& value=call->rows[row];
                const auto entity=graph.find(row+1);
                if (call->phase!=2) {
                    const auto flags=probe.scene.visibilityFlags()[entity.slot];
                    probe.valid &= call->visibility && call->visibility[row].hidden==flags &&
                                   call->visibility[row].localVisible==!(flags&COSMIC_HIDDEN_SELF);
                } else probe.valid &= !call->visibility;
                probe.valid &= value.id==row+1 && value.local.m[12]==graph.local(entity)[3].x &&
                               value.world.m[12]==graph.world(entity)[3].x;
            }
            if (call->phase==0) {
                if (!changes || changes->words || changes->enabled || changes->rows!=130 ||
                    call->bodyCount!=129 || call->fieldCount!=2 ||
                    call->fields[0].value.reference.row!=130 || call->fields[1].value.reference.row!=0) return 1;
                changes->enabled=probe.mode==Mode::BadOffer ? 2 : probe.mode!=Mode::Decline;
                call->rows[129].local.m[12]=13;
                call->visibility[64].localVisible=0;
                return 0;
            }
            if (call->phase==2) {
                probe.valid &= !changes;
                return 0;
            }
            if (call->phase!=1 || bool(changes)!=(probe.mode!=Mode::Decline)) return 1;
            if (changes && (!changes->words || changes->rows!=130 || changes->enabled!=1 ||
                            changes->words[0] || changes->words[1] || changes->words[2])) return 1;
            const auto write=[&](uint32_t row) {
                call->rows[row].local.m[12]=float(call->tick*200+row);
                if (changes && row!=3 && row!=64) changes->words[row/64] |= uint64_t{1}<<(row%64);
            };
            if (call->tick==3) {
                for (uint32_t row=0; row<130; ++row) write(row);
            } else {
                for (auto row : {0u,3u,63u,64u,65u,127u,128u}) write(row);
            }
            call->visibility[3].localVisible=uint8_t(!(call->tick%2));
            call->visibility[64].localVisible=uint8_t(call->tick%2);
            call->visibility[130].localVisible=0; // read-only reference, ignored
            if (call->tick==2) {
                switch (probe.mode) {
                    case Mode::BadPointer: changes->words=nullptr; break;
                    case Mode::BadRows: ++changes->rows; break;
                    case Mode::BadFlag: changes->enabled=0; break;
                    case Mode::BadTail: changes->words[2] |= uint64_t{1}<<63; break;
                    case Mode::BadPose: call->rows[63].local.m[15]=0; break;
                    case Mode::BadVisibility: call->visibility[64].localVisible=2; break;
                    case Mode::WrongOwner:
                        call->rows[128].id=65;
                        call->visibility[128]={COSMIC_HIDDEN_SELF,0};
                        break;
                    case Mode::Failed: changes->words[2]=UINT64_MAX; return 1;
                    default: break;
                }
            }
            return COSMIC_NOTIFY_COMMIT;
        }
    };
    for (auto mode : {Mode::Accept,Mode::Decline,Mode::BadOffer,Mode::BadPointer,Mode::BadRows,
                      Mode::BadFlag,Mode::BadTail,Mode::BadPose,Mode::BadVisibility,Mode::WrongOwner,Mode::Failed}) {
        Document source{131};
        for (uint32_t id=1; id<=130; ++id) {
            Object object{{id},"Actor"};
            if (id==4) {
                object.transform.parent=1;
                object.scripts.push_back(43);
                object.scriptFields=ScriptFields({{43,1,ObjectReference{131}},{43,2,ObjectReference{1}}});
            } else {
                object.body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));
                if (id==65) {
                    object.scripts.push_back(43);
                    object.scripts.push_back(44);
                }
            }
            source.objects.push_back(std::move(object));
        }
        source.objects.push_back({{131,4},"Reference"});
        std::ranges::reverse(source.objects);
        Session scene(std::move(source));
        Probe probe{scene,mode};
        managed::ScriptWorld play(scene,&Probe::batch,&probe,1);
        bool failed=false;
        try { play.start(); } catch (const std::exception&) { failed=true; }
        check(failed==(mode==Mode::BadOffer) && probe.valid,"Unexpected script tracking offer");
        if (failed) {
            check(!scene.playing() && !probe.notices,"Invalid tracking offer entered play");
            continue;
        }
        const auto& graph=scene.world();
        const auto x=[&](uint32_t row) { return graph.local(graph.find(row+1))[3].x; };
        check(x(129)==13 && !scene.visible(graph.find(65)),"Tracking skipped a startup write");
        const bool reject=mode!=Mode::Accept && mode!=Mode::Decline;
        for (uint32_t tick=1; tick<=6; ++tick) {
            if (tick==2) {
                // A previously clean body changes without a transform revision.
                scene.simulate({},nullptr,std::array{VisibilityEdit{graph.find(76),false}});
            }
            if (tick==4) {
                glm::mat4 pose(1);
                pose[3].x=71;
                scene.simulate(std::array{TransformEdit{graph.find(75),pose,graph.find(1)}});
            }
            const auto before=allocations.load();
            const auto expected=reject && tick==2;
            failed=false;
            watching=!expected;
            try { play.fixedUpdate({tick,tick/120.,1./120},{}); }
            catch (const std::exception&) { failed=true; }
            watching=false;
            check(failed==expected && probe.valid,"Invalid tracked tick or stale input rows");
            check(failed || allocations.load()==before,"Tracked script tick allocated");
            const auto committed=tick-uint32_t(failed);
            for (auto row : {0u,3u,63u,64u,65u,127u,128u})
                check(x(row)==float(200*committed+row),"A tracked tick partially committed");
            check(scene.visible(graph.find(4))==!(committed%2) &&
                  scene.visible(graph.find(65))==bool(committed%2) &&
                  scene.localVisible(graph.find(131)) && scene.visible(graph.find(131))==!(committed%2) &&
                  scene.visible(graph.find(76))==(tick<2) && scene.visible(graph.find(129)),
                  "A script visibility edit leaked from another row or failed batch");
            check(x(129)==(tick>=3 ? 729.f : 13.f) && probe.notices==tick-uint32_t(reject && tick>=2),
                  "Tracked rows lost the last lane or sent an invalid confirmation");
        }
        play.stop();
        check(probe.valid && !scene.playing() && scene.visible(scene.world().find(65)) &&
              scene.visible(scene.world().find(76)),"Tracking leaked to stop");
    }
    std::cout << "Tracked and legacy rows, references, retries and full words passed with no hot allocations\n";
}

// A false match could suppress both publication and validation. Exercise
// every lane at both row alignments, with and without script write masks.
void matrixChanges() {
    struct Driver {
        bool tracked;
        uint32_t row{}, lane{};
        float value{};
        static int32_t batch(void* context,const CosmicCall* call) {
            const auto& d=*static_cast<Driver*>(context);
            if (!call->phase) {
                if (!call->updates || call->updates->rows!=257) return 1;
                if (d.tracked) call->updates->enabled=COSMIC_TRACK_SCRIPTS;
            } else if (call->phase==1) {
                if (d.tracked) {
                    if (!call->updates || !call->updates->words) return 1;
                    call->updates->words[d.row/64]|=uint64_t{1}<<(d.row%64);
                }
                call->rows[d.row].local.m[d.lane]=d.value;
            }
            return 0;
        }
    };
    Document doc{257};
    for (uint32_t id=1;id<=257;++id) {
        Object object{{id,0},"Matrix"};
        object.scripts.push_back(43);
        doc.objects.push_back(std::move(object));
    }
    Session scene(std::move(doc));
    uint32_t total{};
    for (bool tracked : {false,true}) {
        Driver driver{tracked};
        managed::ScriptWorld play(scene,&Driver::batch,&driver,1);
        play.start();
        const auto& graph=scene.world();
        uint32_t tick{};
        for (auto row : {63u,64u,256u}) for (uint32_t lane=0;lane<16;++lane) {
            const auto entity=graph.find(row+1);
            const float original=lane%5==0 ? 1.f : 0.f;
            const auto probe=[&](float value,bool invalid,bool changed) {
                driver.row=row;
                driver.lane=lane;
                driver.value=value;
                const auto before=graph.revision();
                CosmicTickSample data{};
                bool rejected=false;
                ++tick;
                try { play.fixedUpdate({tick,tick/120.,1./120.},{},{},&data); }
                catch (const std::invalid_argument&) { rejected=true; }
                check(rejected==invalid && graph.revision()==before+uint32_t(changed) &&
                      (invalid || data.changes==uint32_t(changed)),
                      "Matrix comparison missed an edit, rejection or exact match");
                const auto result=std::bit_cast<CosmicMatrix>(graph.local(entity));
                check(std::bit_cast<uint32_t>(result.m[lane])==
                      std::bit_cast<uint32_t>(changed ? value : original),
                      "A failed or equivalent edit changed a stored matrix");
            };
            probe(original==0 ? -0.f : original,false,false);
            probe(std::numeric_limits<float>::quiet_NaN(),true,false);
            probe(std::numeric_limits<float>::infinity(),true,false);
            probe(-std::numeric_limits<float>::infinity(),true,false);
            if ((lane&3)==3) probe(.5f,true,false);
            else {
                const auto replacement=original==0 ? 0x1p-22f : 0x1.000002p0f;
                probe(replacement,false,true);
                probe(original,false,true);
            }
        }
        total+=tick;
        play.stop();
    }
    std::cout << "Checked " << total << " matrix lane writes including signed zero and nonfinite values\n";
}

void idleUpdates() {
    struct Probe {
        uint32_t flags, calls{};
        uint64_t stopped{};
        static int32_t batch(void* data,const CosmicCall* call) {
            auto& p=*static_cast<Probe*>(data);
            if (call->phase==0) {
                if (!call->startup || call->startup->flags) return 1;
                call->startup->flags=p.flags;
                call->rows[0].local.m[12]=12;
            } else if (call->phase==1) {
                ++p.calls;
                if (call->rows[0].local.m[12]!=12 ||
                    ((p.flags&COSMIC_IDLE_FIXED) && !call->metrics)) return 1;
            } else if (call->phase==2) p.stopped=call->tick;
            else return 1;
            return 0;
        }
    };
    constexpr uint32_t both=COSMIC_IDLE_FIXED | COSMIC_STOP_HEADER;
    constexpr uint32_t count=4096, ticks=512;
    for (const uint32_t flags : std::array<uint32_t,4>{COSMIC_STOP_HEADER,both,
                                                        COSMIC_IDLE_FIXED,both | COSMIC_EVERY_COMMIT}) {
        Document doc{count};
        for (uint32_t i=1;i<=count;++i) {
            Object item{{i,0},"Passive"};
            item.scripts.push_back(71);
            doc.objects.push_back(std::move(item));
        }
        Session scene(std::move(doc));
        Probe probe{flags};
        managed::ScriptWorld play(scene,&Probe::batch,&probe,1);
        bool failed=false;
        try { play.start(); } catch (const std::runtime_error&) { failed=true; }
        check(failed==(flags!=both && flags!=COSMIC_STOP_HEADER),"Invalid idle startup accepted");
        if (failed) {
            check(!scene.playing(),"Failed idle start leaked the play world");
            continue;
        }
        const auto revision=scene.world().revision();
        for (uint32_t i=1;i<=ticks;++i) {
            CosmicTickSample data{};
            data.mode=i==ticks ? COSMIC_PROFILE_SCRIPTS : COSMIC_PROFILE_PHASES;
            const auto observed=i==ticks || i==ticks/2;
            play.fixedUpdate({i,i/120.,1./120.},{},{},observed ? &data : nullptr);
            check(!observed || (data.tick==i && data.bindings==count && data.rows==count &&
                               data.failedStage==COSMIC_STAGE_COMPLETE),"Unobserved idle profile");
        }
        check(scene.world().revision()==revision,"Idle world changed");
        play.stop();
        check(probe.calls==(flags==both ? 2 : ticks) && probe.stopped==ticks && !scene.playing(),
              "Passive callback count or clock changed");
    }
    std::cout << "Idle worlds kept start, profile and stop callbacks, omitting 510 of 512 updates\n";
}

// Startup tracking is independent of fixed updates. A client can ask
// for a compact stop callback, a sparse start, both, or neither.
void startupOptions() {
    enum class Mode { Default, Header, Mask, Both, BadFlags, BadRows, WrongBuffer,
                      Tail, WithoutBuffer, InvalidPose, InvalidVisibility, Reject, StopFailure };
    struct Probe {
        uint32_t count;
        Mode mode;
        uint64_t generation{};
        bool offered{}, compact{}, stopped{}, valid{true};
        static int32_t batch(void* data,const CosmicCall* call) {
            auto& p=*static_cast<Probe*>(data);
            auto* start=call->startup;
            if (call->phase==2) {
                if (p.stopped || start || call->generation!=p.generation || call->updates ||
                    call->visibility || call->spawns || call->bodyCount || call->fields ||
                    call->delta!=1./120.) p.valid=false;
                p.stopped=true;
                p.compact=call->rows==nullptr && !call->bindings && call->bindingCount==0 && call->rowCount==0;
                if (!p.compact && (!call->rows || !call->bindings || call->bindingCount!=p.count ||
                    call->rowCount!=p.count+1)) p.valid=false;
                return p.mode==Mode::StopFailure ? 1 : 0;
            }
            if (call->rowCount!=p.count+1 || call->bindingCount!=p.count || !call->visibility) return 1;
            if (call->phase==1) {
                p.valid &= !start && !call->updates && call->tick==1 && call->generation==p.generation &&
                           call->rows[0].local.m[12]==4 && !call->visibility[p.count-1].localVisible &&
                           call->rows[p.count-1].local.m[12]==7 && !call->rows[p.count].local.m[12];
                return 0;
            }
            if (!start || start->rows!=p.count || start->flags || call->tick) return 1;
            p.generation=call->generation;
            p.offered=start->words!=nullptr;
            if (p.offered) {
                for (uint32_t i=0;i<(p.count+63)/64;++i) if (start->words[i]) return 1;
            }
            const auto mode=p.mode;
            if (mode!=Mode::Default && mode!=Mode::Mask) start->flags|=COSMIC_STOP_HEADER;
            if (mode!=Mode::Default && mode!=Mode::Header) {
                start->flags|=COSMIC_START_WRITES;
                if (start->words) {
                    start->words[0]|=1;
                    start->words[(p.count-1)/64]|=uint64_t{1}<<((p.count-1)%64);
                    if (mode==Mode::Tail)
                        start->words[p.count/64]|=uint64_t{1}<<(p.count%64);
                }
            }
            call->rows[0].local.m[12]=4;
            call->rows[p.count-1].local.m[12]=7;
            call->visibility[p.count-1].localVisible=0;
            call->rows[p.count].local.m[12]=-5; // a read-only reference cannot grant write access
            if (mode==Mode::BadFlags) start->flags|=1u<<31;
            if (mode==Mode::BadRows) ++start->rows;
            if (mode==Mode::WrongBuffer) start->words=nullptr;
            if (mode==Mode::InvalidPose) call->rows[p.count-1].local.m[13]=std::numeric_limits<float>::quiet_NaN();
            if (mode==Mode::InvalidVisibility) call->visibility[p.count-1].localVisible=2;
            return mode==Mode::Reject ? 1 : 0;
        }
    };
    uint32_t cases{};
    for (uint32_t size : {255u,256u,257u,511u,512u,513u,8193u}) {
        for (auto mode : {Mode::Default,Mode::Header,Mode::Mask,Mode::Both,Mode::BadFlags,Mode::BadRows,
                         Mode::WrongBuffer,Mode::Tail,Mode::WithoutBuffer,Mode::InvalidPose,
                         Mode::InvalidVisibility,Mode::Reject,Mode::StopFailure}) {
            if (mode==Mode::Tail && size%64==0) continue;
            if (size<256 && mode!=Mode::Default && mode!=Mode::Header && mode!=Mode::WithoutBuffer) continue;
            if (size>=256 && mode==Mode::WithoutBuffer) continue;
            Document doc{size+1};
            for (uint32_t id=size;id;--id) {
                Object object{{id,0},"Owner"};
                object.scripts.push_back(43);
                if (id==1) object.scriptFields=ScriptFields({{43,1,ObjectReference{size+1}}});
                doc.objects.push_back(std::move(object));
            }
            doc.objects.push_back({{size+1,0},"Read-only"});
            Session scene(std::move(doc));
            Probe probe{size,mode};
            managed::ScriptWorld play(scene,&Probe::batch,&probe,1);
            bool failed=false;
            try { play.start(); } catch (const std::exception&) { failed=true; }
            const bool expect=mode>=Mode::BadFlags && mode<=Mode::Reject;
            check(failed==expect && probe.offered==(size>=256),"Incorrect startup acceptance");
            if (!failed) {
                const auto& graph=scene.world();
                check(graph.world(graph.find(1))[3].x==4 && graph.world(graph.find(size))[3].x==7 &&
                      graph.world(graph.find(size+1))[3].x==0 && !scene.visible(graph.find(size)),
                      "Startup lost writes or accepted a reference write");
                play.fixedUpdate({1,1./120.,1./120.},{});
                bool stopFailed=false;
                try { play.stop(); } catch (const std::exception&) { stopFailed=true; }
                check(stopFailed==(mode==Mode::StopFailure),"Lost a shutdown failure");
                check(probe.compact==(mode!=Mode::Default && mode!=Mode::Mask),"Wrong stop representation");
            }
            check(!scene.playing() && probe.valid && probe.stopped && scene.visible(scene.world().find(size)) &&
                  scene.world().local(scene.world().find(1))[3].x==0,"Startup or stop left partial edits");
            ++cases;
        }
    }
    std::cout << "Checked " << cases << " startup masks, read-only rows and stop payloads\n";
}

// Compare every borrowed row with the graph before the next dispatch.
// Row order, graph slots and ancestor order are deliberately different.
void trackedScripts() {
    enum class Mode { Dense, Scripts, Tail, BadPose, BadShow, Reject };
    struct Probe {
        Session& scene;
        uint32_t count;
        Mode mode;
        bool linked, valid{true};
        uint32_t notices{};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& p=*static_cast<Probe*>(context);
            const auto& graph=p.scene.world();
            auto* changes=call->updates;
            if (call->phase==COSMIC_COMMITTED) {
                ++p.notices;
                p.valid &= !changes && !call->rows && !call->visibility;
                return 0;
            }
            if (call->rowCount!=p.count+uint32_t(p.linked) || call->bindingCount!=p.count+1 ||
                !call->rows || call->bodyCount || call->spawns) return 1;
            for (uint32_t i=0;i<call->rowCount;++i) {
                const auto& row=call->rows[i];
                auto entity=graph.find(i+1);
                p.valid &= row.id==i+1 && std::bit_cast<glm::mat4>(row.local)==graph.local(entity) &&
                           std::bit_cast<glm::mat4>(row.world)==graph.world(entity);
                if (call->phase!=2) {
                    const auto flags=p.scene.visibilityFlags()[entity.slot];
                    p.valid &= call->visibility && call->visibility[i].hidden==flags &&
                               call->visibility[i].localVisible==!(flags&COSMIC_HIDDEN_SELF);
                } else p.valid &= !call->visibility;
            }
            if (call->phase==2) { p.valid &= !changes; return 0; }
            if (!call->phase) {
                if (!changes || changes->words || changes->enabled || changes->rows!=p.count) return 1;
                changes->enabled=p.mode==Mode::Dense ? 0u : unsigned(COSMIC_TRACK_SCRIPTS);
                call->rows[0].local.m[12]=11;
                call->visibility[p.count-1].localVisible=0;
                return 0;
            }
            if (bool(changes)!=(p.mode!=Mode::Dense)) return 1;
            if (changes) {
                if (!changes->words || changes->rows!=p.count || changes->enabled!=COSMIC_TRACK_SCRIPTS)
                    return 1;
                for (uint32_t i=0;i<(p.count+63)/64;++i) if (changes->words[i]) return 1;
            }
            const auto mark=[&](uint32_t i) {
                if (changes) changes->words[i>>6] |= uint64_t{1}<<(i&63);
            };
            const auto write=[&](uint32_t i) {
                call->rows[i].local.m[12]=float(call->tick*1024+i);
                mark(i);
            };
            const auto show=[&](uint32_t i) {
                call->visibility[i].localVisible^=1;
                mark(i);
            };
            switch (call->tick%7) {
                case 0: for (uint32_t i=0;i<p.count;++i) write(i); break;
                case 1: write(0); show(0); break;
                case 2: write(63); write(64); show(1); show(64); break;
                case 3: write(p.count-1); mark(5); mark(5); break;
                case 4: show(1); break;
                case 5: write(1); write(3); write(6); break;
                default: break;
            }
            if (call->tick==9) {
                switch (p.mode) {
                    case Mode::Tail: changes->words[(p.count-1)/64]|=UINT64_C(1)<<63; break;
                    case Mode::BadPose: call->rows[64].local.m[15]=0; break;
                    case Mode::BadShow: call->visibility[64].localVisible=2; break;
                    case Mode::Reject: changes->words[0]=UINT64_MAX; return 1;
                    default: break;
                }
            }
            return COSMIC_NOTIFY_COMMIT;
        }
    };
    uint32_t ticks{};
    uint64_t checks{};
    for (bool tree : {false,true}) for (bool linked : {false,true}) for (uint32_t size : {256u,257u,513u}) {
        std::array<float,513> dense{};
        std::array<uint8_t,513> display{};
        for (auto mode : {Mode::Dense,Mode::Scripts,Mode::Tail,Mode::BadPose,Mode::BadShow,Mode::Reject}) {
            if (mode==Mode::Tail && !(size%64)) continue;
            Document doc{size+1};
            for (uint32_t id=1;id<=size;++id) {
                Object object{{id,tree ? id/2u : 0u},"Script"};
                object.scripts.push_back(43);
                if (id==1) {
                    object.scripts.push_back(44);
                    if (linked) object.scriptFields=ScriptFields({{43,1,ObjectReference{size+1}}});
                }
                doc.objects.push_back(std::move(object));
            }
            doc.objects.push_back({{size+1,tree ? 2u : 0u},"Static"});
            std::mt19937 random(size+177);
            std::ranges::shuffle(doc.objects,random);
            Session scene(std::move(doc));
            Probe probe{scene,size,mode,linked};
            managed::ScriptWorld play(scene,&Probe::batch,&probe,1);
            play.start();
            const auto& graph=scene.world();
            const bool faulty=mode!=Mode::Dense && mode!=Mode::Scripts;
            check(!scene.localVisible(graph.find(size)) && graph.local(graph.find(1))[3].x==11,
                  "Script tracking lost a startup edit");
            for (uint32_t tick=1;tick<=24;++tick) {
                if (tick==17) scene.simulate({},nullptr,std::array{VisibilityEdit{graph.find(20),false}});
                if (tick==21) {
                    glm::mat4 pose(1);
                    pose[3].x=-91;
                    scene.simulate(std::array{TransformEdit{graph.find(size),pose,graph.find(4)}});
                }
                const auto old=graph.revision(),shown=scene.visibilityRevision();
                const bool bad=faulty && tick==9;
                const auto start=allocations.load();
                CosmicTickSample data{};
                bool failed=false;
                watching=!bad;
                try { play.fixedUpdate({tick,tick/120.,1./120.},{},{},&data); }
                catch (const std::exception&) { failed=true; }
                watching=false;
                check(failed==bad && probe.valid && (bad || start==allocations.load()),
                      "Unexpected script mask, stale descendant or hot allocation");
                if (bad) check(old==graph.revision() && shown==scene.visibilityRevision(),
                               "Rejected script tick published a partial change");
                if (mode==Mode::Scripts)
                    check(bool(data.sparse)==(tick>=2 && tick!=17 && tick<21),"Failed script refresh fallback");
                check(probe.notices==tick-uint32_t(faulty && tick>=9),"Incorrect checkpoint confirmation");
                ++ticks;
                checks+=size+uint32_t(linked);
            }
            for (uint32_t i=0;i<size;++i) {
                const auto entity=graph.find(i+1);
                auto x=graph.world(entity)[3].x;
                auto flags=scene.visibilityFlags()[entity.slot];
                if (mode==Mode::Dense) { dense[i]=x; display[i]=flags; }
                if (mode==Mode::Scripts) check(dense[i]==x && display[i]==flags,"Script mask changed the result");
            }
            play.stop();
            check(!scene.playing() && probe.valid && scene.visible(scene.world().find(size)),
                  "Tracked script writes leaked to the editor");
        }
    }
    std::cout << "Checked " << checks << " script rows in " << ticks
              << " ticks with hierarchy, links, rollback and no successful tick allocations\n";
}

// Compare the native row stream with the general edit transaction after
// every callback. The scripted rows, linked target and graph slots have
// different extents. A failed worker must leave even affected() intact.
void denseScripts() {
    constexpr uint32_t count=4101;
    struct Probe {
        Session& scene;
        bool tracked;
        uint32_t failure;
        bool valid{true};
        uint32_t notices{};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& p=*static_cast<Probe*>(context);
            if (call->phase==COSMIC_COMMITTED) { ++p.notices; return 0; }
            if (call->phase==2) return 0;
            auto* changes=call->updates;
            if (call->rowCount!=count+1 || call->bindingCount!=count) return 1;
            if (!call->phase) {
                if (!changes || changes->rows!=count || changes->words) return 1;
                if (p.tracked) changes->enabled=COSMIC_TRACK_SCRIPTS;
                call->visibility[4].localVisible=0;
                return 0;
            }
            if (bool(changes)!=p.tracked || (changes && !changes->words)) return 1;
            const auto& graph=p.scene.world();
            for (uint32_t i=0;i<call->rowCount;++i) {
                auto& row=call->rows[i];
                auto e=graph.find(i+1);
                p.valid &= row.id==i+1 && row.world.m[12]==graph.world(e)[3].x &&
                           row.local.m[12]==graph.local(e)[3].x &&
                           call->visibility[i].hidden==p.scene.visibilityFlags()[e.slot];
                if (i==count) {
                    // A borrowed link has no write bit. Even bogus output
                    // must not change its target or survive the next refresh.
                    row.local.m[12]=std::numeric_limits<float>::quiet_NaN();
                    continue;
                }
                if (call->tick==2 && (i&1)) continue;
                if (call->tick==5 && i!=63) continue;
                if (p.tracked) changes->words[i>>6]|=uint64_t{1}<<(i&63);
                if (call->tick==3) {
                    row.local.m[3]=-0.f;
                    continue;
                }
                row.local.m[12]=float(call->tick*8192+i);
                if (call->tick==4 && i==4) call->visibility[i].localVisible=1;
                if (call->tick==6) row.id=count+1;
                // A zero scale is a valid affine pose. Reject the next
                // frame for changing the homogeneous row instead.
                if (call->tick==6 && i==count-1) row.local.m[10]=0;
                if (call->tick!=7) continue;
                if (p.failure==0 && i==count-1) row.local.m[15]=0;
                if (p.failure==1 && i==128) row.local.m[6]=std::numeric_limits<float>::quiet_NaN();
                if (p.failure==2 && i<2) row.local.m[12]=std::numeric_limits<float>::max();
            }
            return COSMIC_NOTIFY_COMMIT;
        }
    };
    uint32_t total{};
    for (uint32_t failure : {0u,1u,2u}) for (unsigned workers : {1u,4u}) {
        Document doc{count+3};
        for (uint32_t id=1;id<=count+3;++id) {
            const uint32_t parent=id>count ? 2 : (id%4==1 ? 0 : id-1);
            Object object{{id,parent},"Pose"};
            if (id<=count) object.scripts.push_back(43);
            if (id==1) object.scriptFields=ScriptFields({{43,1,ObjectReference{count+1}}});
            doc.objects.push_back(std::move(object));
        }
        if (failure!=0) {
            std::mt19937 random(177+failure);
            std::ranges::shuffle(doc.objects,random);
        }
        Session reference(doc),subject(std::move(doc));
        Probe dense{reference,false,failure},stream{subject,true,failure};
        managed::ScriptWorld first(reference,&Probe::batch,&dense,1);
        managed::ScriptWorld second(subject,&Probe::batch,&stream,workers);
        first.start();
        second.start();
        const auto& a=reference.world();
        const auto& b=subject.world();
        const auto exact=[](auto left,auto right) {
            return left.size_bytes()==right.size_bytes() &&
                   (!left.size() || std::memcmp(left.data(),right.data(),left.size_bytes())==0);
        };
        for (uint32_t tick=1;tick<=9;++tick) {
            const auto before=b.revision(),visible=subject.visibilityRevision();
            const auto affected=std::vector<uint32_t>(b.affected().begin(),b.affected().end());
            const bool bad=tick==7;
            const auto advance=[&](managed::ScriptWorld& play) {
                CosmicTickSample data{};
                bool failed=false;
                const auto initial=allocations.load();
                watching=!bad;
                try { play.fixedUpdate({tick,tick/120.,1./120.},{},{},&data); }
                catch (const std::invalid_argument&) { failed=true; }
                watching=false;
                check(bad==failed && (bad || initial==allocations.load()),
                      "Unexpected rejection or hot allocation in dense script transaction");
                return data.changes;
            };
            const auto expected=advance(first);
            const auto observed=advance(second);
            check(dense.valid && stream.valid && expected==observed &&
                  stream.notices==tick-uint32_t(tick>=7) && dense.notices==stream.notices,
                  "Stale pose input, commit count or callback notification");
            check(a.revision()==b.revision() && reference.visibilityRevision()==subject.visibilityRevision() &&
                  exact(a.localMatrices(),b.localMatrices()) && exact(a.matrices(),b.matrices()) &&
                  exact(reference.visibilityFlags(),subject.visibilityFlags()) && exact(a.affected(),b.affected()),
                  "Pose stream diverged from the serial edit transaction");
            if (tick>=6)
                check(b.local(b.find(count))[2][2]==0,"Zero scale lost during a dense script update");
            if (bad || tick==3)
                check(before==b.revision() && visible==subject.visibilityRevision() &&
                      exact(std::span(affected),b.affected()),"Failed or empty batch changed graph state");
            ++total;
        }
        second.stop();
        first.stop();
        check(!subject.playing() && !reference.playing() && subject.visible(subject.world().find(5)),
              "Dense batch leaked a visibility change to the authoring world");
    }
    std::cout << "Compared " << total << " dense script transactions, including discarded worker output\n";
}

void trackedPools() {
    enum class Mode { Dense, Bodies, Pools, BadOffer, BadMode, BadTail, Reject };
    struct Probe {
        Session& scene;
        Mode mode;
        std::array<uint32_t,65> roots{};
        bool valid{true};
        static int32_t batch(void* context,const CosmicCall* call) {
            auto& probe=*static_cast<Probe*>(context);
            const auto mode=probe.mode;
            auto* changes=call->updates;
            auto& scene=probe.scene;
            if (call->phase==0) {
                if (!changes || changes->words || changes->enabled || changes->rows!=131 ||
                    !call->spawns || call->spawns->count!=65 || call->rowCount!=196 ||
                    call->spawns->membership[2]!=UINT32_MAX) return 1;
                for (uint32_t i=0;i<65;++i) probe.roots[i]=call->spawns->entries[i].rootRow;
                changes->enabled=mode==Mode::Dense ? 0u : mode==Mode::Bodies ? 1u : mode==Mode::BadOffer ? 3u : 2u;
                return 0;
            }
            if (call->phase==2) {
                probe.valid &= !changes && !call->spawns;
                return 0;
            }
            if (call->phase!=1 || bool(changes)!=(mode!=Mode::Dense)) return 1;
            if (changes && (changes->enabled!=(mode==Mode::Bodies ? 1u : 2u) || changes->rows!=131 ||
                            !changes->words || changes->words[0] || changes->words[1] || changes->words[2])) return 1;
            const auto& graph=scene.world();
            for (uint32_t i=0;i<call->rowCount;++i) {
                const auto& row=call->rows[i];
                auto owner=graph.find(row.id);
                if (!owner || row.world.m[12]!=graph.world(owner)[3].x ||
                    row.local.m[12]!=graph.local(owner)[3].x ||
                    call->visibility[i].hidden!=scene.visibilityFlags()[owner.slot] ||
                    call->visibility[i].localVisible!=uint8_t(scene.localVisible(owner))) probe.valid=false;
            }
            const auto tick=call->tick;
            call->rows[2].local.m[12]=float(tick); // Ordinary, never marked.
            for (uint32_t i : {0u,31u,63u,64u}) {
                uint32_t first=probe.roots[i];
                if (changes && mode!=Mode::Bodies) {
                    for (auto row : {first,first+1}) changes->words[row>>6]|=uint64_t{1}<<(row&63);
                }
                call->rows[first].local.m[12]=float(tick*100+i);
                call->visibility[first].localVisible=uint8_t(tick&1);
            }
            if (tick==3) {
                if (mode==Mode::BadMode) changes->enabled=1;
                if (mode==Mode::BadTail) changes->words[2]|=8;
                if (mode==Mode::Reject) { changes->words[2]=UINT64_MAX; return 1; }
            }
            return 0;
        }
    };
    for (auto mode : {Mode::Dense,Mode::Bodies,Mode::Pools,Mode::BadOffer,Mode::BadMode,Mode::BadTail,Mode::Reject}) {
        Document doc{4};
        Object root{{1},"Pool"};
        root.scripts.push_back(43);
        root.scriptFields=ScriptFields({{43,1,ObjectReference{3}}});
        Object child{{2,1},"Child"};
        child.scripts.push_back(44);
        Object ordinary{{4},"Ordinary"};
        ordinary.scripts.push_back(45);
        doc.objects.push_back(std::move(ordinary));
        doc.objects.push_back({{3,2},"Reference"});
        doc.objects.push_back(std::move(child));
        doc.objects.push_back(std::move(root));
        Session scene(std::move(doc));
        Probe probe{scene,mode};
        managed::ScriptWorld play(scene,&Probe::batch,&probe,1,nullptr,std::array{CosmicPoolRule{43,65,0}});
        bool rejected=false;
        try { play.start(); } catch (const std::exception&) { rejected=true; }
        check(rejected==(mode==Mode::BadOffer) && scene.playing()!=rejected,"Incorrect pool tracking offer");
        if (rejected) continue;
        const auto& graph=scene.world();
        for (uint32_t tick=1;tick<=10;++tick) {
            if (tick==5) scene.simulate({},nullptr,std::array{VisibilityEdit{graph.find(6),false}});
            if (tick==8) {
                glm::mat4 pose(1);
                pose[3].x=71;
                scene.simulate(std::array{TransformEdit{graph.find(5),pose,{}}});
            }
            bool bad=tick==3 && (mode==Mode::BadMode || mode==Mode::BadTail || mode==Mode::Reject);
            const auto prior=allocations.load();
            CosmicTickSample data{};
            bool failed=false;
            watching=!bad;
            try { play.fixedUpdate({tick,tick/120.,1./120.},{},{},&data); }
            catch (const std::exception&) { failed=true; }
            watching=false;
            check(failed==bad && probe.valid && (bad || prior==allocations.load()),"Invalid inputs or hot pool allocation");
            const auto accepted=tick-uint32_t(bad);
            check(graph.world(graph.find(4))[3].x==float(accepted) &&
                  graph.world(graph.find(196))[3].x==float(100*accepted+64) &&
                  scene.visible(graph.find(196))==bool(accepted&1),"Wrong pool publication or incomplete rollback");
            if (mode==Mode::Pools)
                check(bool(data.sparse)==(tick>=2 && tick!=5 && tick<8),"Pool fallback refreshed the wrong tick");
        }
        play.stop();
        check(!scene.playing() && probe.valid,"Pool tracking survived play");
    }
    std::cout << "Dense, body-only and pooled masks matched all inherited poses and recovered from rejected ticks\n";
}

void exercise(bool linked) {
    // Explicit calls cannot be elided like a new-expression. Confirm that
    // the executable really intercepts allocations before testing for zero.
    WorkBatch testPool(3);
    watching = true;
    testPool.run(32,[](size_t) {
        ::operator delete(::operator new(8));
        ::operator delete[](::operator new[](16,std::align_val_t{64}),std::align_val_t{64});
    });
    watching = false;
    check(allocations >= 64 && bytes >= 768,"C++ allocation probe is inactive");
    allocations = 0;
    bytes = 0;

    Document doc{groups*width+1};
    for (uint32_t i = 0; i < groups*width; ++i) {
        Object object{{i+1,i%width ? i : 0},"part"};
        if (!(i%width)) {
            object.scripts.push_back(43);
            if (linked)
                object.scriptFields = ScriptFields({{43,1,ObjectReference{i+width}},{43,2,ObjectReference{doc.lastId}}});
        }
        doc.objects.push_back(std::move(object));
    }
    doc.objects.push_back({{doc.lastId},"stationary",{},Camera{}});
    std::mt19937 random(35147);
    std::ranges::shuffle(doc.objects,random);
    Session scene(std::move(doc));
    Driver driver;
    driver.linked = linked;
    DiagnosticLog log(7);
    managed::ScriptWorld play(scene,dispatch,&driver,4,linked ? &log : nullptr);
    FrameScheduler scheduler({{120,12},4});
    FrameCallbacks game;
    managed::TickProfiler profile(std::pmr::get_default_resource());
    if (linked) profile.configure(0,COSMIC_PROFILE_PHASES,0);
    game.fixedUpdate = [&](const FixedTime& time) { play.fixedUpdate(time,{1,0},{},profile.begin()); };
    game.render = [](const FrameTime& time) { return time.attempt ? FrameResult::Complete : FrameResult::Retry; };
    play.start();
    // Count from the first fixed tick. Only startup and teardown are excluded.
    watching = true;
    for (uint32_t i = 0; i < frames; ++i) {
        check(scheduler.advance({},game) == FrameResult::Retry,"Missing frame retry");
        check(scheduler.advance({},game) == FrameResult::Complete,"Missing completed frame");
        std::array<CosmicTickSample,4> sample;
        const auto page=profile.read(linked ? i*4 : 0,sample);
        check(page.count==(linked ? 4u : 0u) && !page.missed,"Graphics retry duplicated a tick sample");
        if (linked) for (uint32_t j=0; j<4; ++j) {
            const auto& tick=sample[j];
            check(!tick.failedStage && tick.sequence==i*4+j+1 && tick.tick==tick.sequence &&
                  tick.bindings==groups && tick.rows==groups*2+1 && tick.mode==COSMIC_PROFILE_PHASES,
                  "Wrong tick sample after graphics retry");
        }
    }
    watching = false;
    check(driver.starts == 1 && driver.ticks == frames*4 && scheduler.completed() == frames,"Duplicated gameplay");
    for (uint32_t group = 0; group < groups; ++group) {
        const auto id = (group+1)*width;
        const auto position = scene.world().world(scene.world().find(id))[3].x;
        check(position == float(frames*(group == 0 ? 3 : group%2 == 0 ? 2 : 1)),"Incorrect child world pose");
    }
    play.stop();
    const auto records = log.read();
    check(records.records.size()==(linked ? 7u : 0u),"Wrong script log size");
    if (linked)
        check(records.missed+7==driver.ticks && records.records.back().source.tick==driver.ticks &&
              records.records.back().source.object==1 && records.records.back().source.script==43,
              "Incorrect callback context");
    check(driver.stops == 1 && !scene.playing() && scene.world().world(scene.world().find(width))[3].x == 0,
          "Play world survived shutdown");
    std::cout << groups << " script rows, " << (linked ? groups+1 : 0) << " linked targets, "
              << groups*width+1 << " transforms, " << driver.ticks
              << " ticks and " << frames << " retries, native C++ allocations=" << allocations
              << " bytes=" << bytes << '\n';
    check(allocations == 0,"Native simulation allocated during a tick");
}
} // namespace

int main() {
    try {
        managed::TickProfiler constrained(std::pmr::null_memory_resource());
        bool rejected=false;
        try { constrained.configure(0,COSMIC_PROFILE_PHASES,1); }
        catch (const std::bad_alloc&) { rejected=true; }
        check(rejected && !constrained.begin() && !constrained.read(0,{}).version,
              "Failed profile allocation changed the active mode");
        ringStorage();
        exercise(false);
        exercise(true);
        committedTick();
        trackedRows();
        matrixChanges();
        trackedScripts();
        denseScripts();
        startupOptions();
        idleUpdates();
        trackedPools();
        structuralFailures();
        catalogAllocations();
        sharedAllocations();
        groupFailures();
        playFailures();
        pooledLaunch();
        migrationFailures();
        boundsAllocations();
        return 0;
    } catch (const std::exception& e) {
        watching = false;
        std::cerr << e.what() << '\n';
        return 1;
    }
}
