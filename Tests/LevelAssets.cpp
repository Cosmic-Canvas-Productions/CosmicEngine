#include "ContentFixture.hpp"
#include <Content/LevelAssets.hpp>
#include <Core/JobScheduler.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <future>
#include <chrono>
#include <thread>
#include <iostream>

namespace {
using namespace content_test;
namespace sc=cosmic::scene;

sc::Document scene(uint64_t id, sc::AssetIds materials) {
    sc::Document result;
    result.objects.emplace_back().mesh=sc::Mesh{id,std::move(materials)};
    return result;
}

void limits(float density) {
    Fixture f;
    f.options.chartDensity=density;
    const auto library=f.create();
    const auto index=f.root/"Game.cindex";
    const auto full=library->stats().payloadBytes;
    const auto layer=library->material(1)->data->bytes();
    const auto shapeBytes=library->mesh(1)->cookedBytes();
    check(full==shapeBytes+layer*2,"Unexpected fixture");
    const auto left=scene(1,{1,1}), right=scene(1,{2,2}), both=scene(1,{1,2});
    const auto none=sc::Document{};
    std::stop_source stop;
    stop.request_stop();
    reject([&] { cc::StreamPack::saveNew(*library,f.pack,index,stop.get_token()); });
    check(!fs::exists(f.pack) && !fs::exists(index),"Cancelled publication");
    cc::StreamPack::saveNew(*library,f.pack,index);
    const auto original=f.root/"Eager.cpack";
    library->saveNew(original);
    check(read(original)==read(f.pack),"Index changed ordinary pack bytes");
    reject([&] { cc::StreamPack::saveNew(*library,f.pack,index); });
    reject([&] { cc::StreamPack::open(f.pack,index,full,stop.get_token()); });
    auto store=cc::StreamPack::open(f.pack,index,full);
    check(std::ranges::equal(store.catalog().entries(),library->catalog().entries()) &&
          store.openBytes()<fs::file_size(f.pack) && store.payloadLimit()==full &&
          !store.activeBytes() && !store.peakBytes(),"Opened extra data or wrong catalog");
    reject([&] { store.prepare(scene(2,{1,2})); });
    reject([&] { store.prepare(scene(1,{1})); });
    reject([&] { store.prepare(scene(1,{1,9})); });
    reject([&] { store.prepare(left,{},stop.get_token()); });
    check(!store.levelCount() && !store.plan().overlap && store.together()==cc::StreamCosts{},
          "Unexpected resident set in a generic pack");
    reject([&] { store.prepareTogether(); });
    check(!store.peakBytes(),"Invalid bindings charged payload");
    auto empty=store.prepare(none);
    check(!empty->usage().bytesRead && !store.activeBytes(),"Empty document loaded art");
    auto active=store.prepare(left,empty);
    check(active->meshes().size()==1 && active->materials().size()==1 &&
          active->usage().residentBytes==full-layer && store.activeBytes()==full-layer &&
          active->usage().addedBytes()==full-layer && active->usage().bytesRead>full-layer &&
          bool(active->meshes()[0].charts)==bool(density),"Selective load failed");
    auto repeated=store.prepare(left,active);
    check(repeated->sameSelection(*active) && !repeated->usage().bytesRead &&
          repeated->usage().reusedBytes==full-layer && repeated->usage().reusedMeshes==1 &&
          repeated->usage().reusedLayers==1 && repeated->meshes()[0].data==active->meshes()[0].data,
          "Repeated a physical read");
    auto next=store.prepare(right,active);
    check(next->usage().addedBytes()==layer && store.activeBytes()==full &&
          next->usage().reusedBytes==shapeBytes && !active->sameSelection(*next) &&
          next->materials().front().id==2,"Material override changed residency of unrelated geometry");
    auto pinned=next->materials()[0].data;
    next.reset();
    check(store.activeBytes()==full,"Retained pixels were not charged");
    reject([&] { store.prepare(both,active); });
    pinned.reset();
    check(store.activeBytes()==full-layer,"Retired pixels still charged");
    auto latest=store.prepare(both,active);
    repeated.reset();
    active.reset();
    auto geometry=latest->meshes()[0].data;
    auto charts=latest->meshes()[0].charts;
    latest.reset();
    const auto geometryBytes=geometry->bytes(), chartBytes=charts ? charts->bytes() : 0;
    check(store.activeBytes()==shapeBytes && geometryBytes+chartBytes==shapeBytes,"Missing shape data");
    geometry.reset();
    check(store.activeBytes()==chartBytes,"A retained chart pinned the mesh payload");
    charts.reset();
    geometry=store.prepare(both)->meshes()[0].data;
    check(store.activeBytes()==geometryBytes,"A retained mesh pinned its lighting charts");
    geometry.reset();
    check(!store.activeBytes() && store.peakBytes()==full,"Leaked page or wrong peak");

    auto constrained=cc::StreamPack::open(f.pack,index,full-1);
    auto live=constrained.prepare(left);
    reject([&] { constrained.prepare(left,empty); });
    bool specific=false;
    try { constrained.prepare(right,live); }
    catch (const cc::PayloadLimitExceeded& e) {
        specific=e.active==full-layer && e.requested==layer && e.limit==full-1;
    }
    check(specific && constrained.activeBytes()==full-layer && constrained.peakBytes()==full-layer &&
          !constrained.prepare(left,live)->usage().bytesRead,"Failed budget displaced active data");
    reject([&] { constrained.prepare(left,live,stop.get_token()); });
    check(live->materials()[0].data->surface==library->material(1)->data->surface,"Cancellation damaged live data");
    auto denied=cc::StreamPack::open(f.pack,index,0);
    check(!denied.prepare(none)->usage().residentBytes,"Zero budget charged empty space");
    reject([&] { denied.prepare(left); });

    // Each winning future pins the only remaining layer. Exactly one
    // reservation can fit, regardless of thread order or task duration.
    for (int round=0;round<8;++round) {
        auto initial=store.prepare(left);
        std::array<std::future<cc::LevelAssetsPtr>,8> jobs;
        for (auto& job : jobs) job=std::async(std::launch::async,[&] { return store.prepare(right,initial); });
        cc::LevelAssetsPtr winner;
        int deniedCount{};
        for (auto& job : jobs) {
            try { auto view=job.get(); check(!winner,"Racing reads exceeded budget"); winner=std::move(view); }
            catch (const cc::PayloadLimitExceeded&) { ++deniedCount; }
        }
        check(winner && deniedCount==7 && store.activeBytes()==full && winner->usage().addedBytes()==layer,
              "Reservations raced or double-charged a shared page");
    }
    check(!store.activeBytes(),"Worker payload remained after the reads");
}

void profiles() {
    Fixture f;
    auto first = f.create();
    const auto recipe = read(f.recipe);
    auto source = profiled(recipe);
    write(f.recipe,source);
    auto lib = cc::Library::open(f.recipe,first);
    const cc::SurfaceProfile fabric{cc::SurfaceModel::Textile,.44f};
    const cc::SurfaceProfile pane{cc::SurfaceModel::Glass,1,1.41f,.18f};
    auto verify = [&](const auto& assets) {
        const auto& a = *assets.materials()[0].data;
        const auto& b = *assets.materials()[1].data;
        check(a.profile == fabric && a.cutoff == .2f && b.profile == pane && b.cutoff == 0,
              "Optical profile mismatch");
        check(a.color == first->material(1)->data->color && b.surface == first->material(2)->data->surface,
              "Optics changed a texture channel");
    };
    verify(*lib);
    check(lib->stats().imagesDecoded == 0 && lib->stats().materialsReused == 0,
          "Material profile changes should reuse channels only");
    // Clone the original glTF, with its original material settings.
    // The identical pixels must not alias incompatible surface models.
    const auto extended = f.directory/"Extended.json";
    write(f.source/"Copy.gltf",model());
    const auto added = cc::Loader(2).addSource(f.recipe,"Source/Copy.gltf",extended,{},lib);
    check(added->stats().pixelStreams == 4 && added->material(4)->data->profile == cc::SurfaceProfile{},
          "Aliased materials with different optical properties");
    verify(*cc::Library::open(extended));
    auto index = f.root/"Profile.cindex";
    cc::StreamPack::saveNew(*added,f.pack,index);
    check(read(f.pack).at(7)==4,"Profile pack version");
    verify(*cc::Library::open(f.pack));
    auto store = cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto loaded = store.prepare(scene(1,{1,2}));
    verify(*loaded);
    check(store.activeBytes()==first->stats().payloadBytes,"Pack metadata charged as texture bytes");

    auto alternate = change(source,R"("model":"textile","transmission":0.44)",
                                   R"("model":"foliage","thickness":0.72)");
    alternate = change(alternate,R"("model":"glass","ior":1.41,"opticalDepth":0.18)",
                                 R"("model":"solid","wettable":0.15)");
    write(f.recipe,alternate);
    auto other = cc::Library::open(f.recipe,lib);
    check(other->material(1)->data->profile == cc::SurfaceProfile{cc::SurfaceModel::Foliage,.72f} &&
          other->material(2)->data->profile == cc::SurfaceProfile{cc::SurfaceModel::Solid,.15f},
          "Foliage or wettable material ignored");
    const auto lamp = change(alternate,R"("model":"solid","wettable":0.15)",R"("model":"emitter","nits":3000)");
    write(f.recipe,lamp);
    auto emitting=cc::Library::open(f.recipe,other);
    const auto lightPack=f.root/"Light.cpack",lightIndex=f.root/"Light.cindex";
    cc::StreamPack::saveNew(*emitting,lightPack,lightIndex);
    auto stream=cc::StreamPack::open(lightPack,lightIndex,first->stats().payloadBytes);
    auto lit=stream.prepare(scene(1,{2,2}));
    const auto& pixels=*lit->materials().front().data;
    check(pixels.profile==cc::SurfaceProfile{cc::SurfaceModel::Emitter,3000} &&
          pixels.profile==cc::Library::open(lightPack)->material(2)->data->profile,"Lost emitted luminance");
    const auto nits=pixels.profile.radiance(std::array<uint8_t,8>{0,255,255,255,255,0,255,255});
    check(nits==glm::vec3(1500,1500,3000),"Emission was not averaged in linear light");
    for (const auto& invalid : {change(source,"1.41","0.95"),change(source,"0.18","-0.1"),
            change(lamp,"3000","100001"),change(lamp,"3000","-1"),
            change(source,R"("model":"textile","transmission":0.44)",R"("model":"emitter")"),
            change(source,"0.44","1.1"),change(source,"transmission","unknown"),
            change(source,R"("model":"textile","transmission":0.44)",R"("model":"glass")"),
            change(source,"glass","invalid"),change(alternate,"0.72","3"),change(alternate,"0.15","-1")}) {
        write(f.recipe,invalid);
        reject([&] { (void)cc::Library::open(f.recipe,lib); });
    }
    write(f.recipe,recipe);
    auto original = cc::Library::open(f.recipe,lib);
    const auto oldPack=f.root/"Standard.cpack";
    original->saveNew(oldPack);
    check(read(oldPack).at(7)==2 && original->material(2)->data->profile==cc::SurfaceProfile{},
          "Did not restore original material format");
}

void aliases() {
    Fixture f;
    const auto first=f.create();
    const fs::path extra="Source/Copy.gltf";
    write(f.directory/extra,change(model(),"Shape.bin","Extra.bin"));
    write(f.source/"Extra.bin",shape());
    auto shared=cc::Loader(2).addSource(f.recipe,extra,f.directory/"Paired.library.json",{},first);
    check(shared->stats().geometryStreams==1 && shared->stats().pixelStreams==2,"Missing shared fixture");
    const auto index=f.root/"Paired.cindex";
    cc::StreamPack::saveNew(*shared,f.pack,index);
    auto store=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto original=store.prepare(scene(1,{1,2}));
    auto alias=store.prepare(scene(2,{3,4}),original);
    check(!original->sameSelection(*alias) && alias->usage().bytesRead==0 &&
          alias->meshes()[0].id==2 && alias->materials()[0].id==3 &&
          alias->meshes()[0].data==original->meshes()[0].data &&
          alias->materials()[1].data==original->materials()[1].data,"Alias-only scene performed IO");
    auto both=scene(2,{3,4});
    both.objects.emplace_back().mesh=sc::Mesh{1,{1,2}};
    auto merged=store.prepare(both,alias);
    check(merged->meshes().size()==2 && merged->materials().size()==4 &&
          merged->meshes()[1].storage==cc::Storage{0,0} && merged->materials()[3].storage==cc::Storage{1,1} &&
          merged->usage().geometryStreams==1 && merged->usage().pixelStreams==2 && !merged->usage().bytesRead &&
          merged->usage().residentBytes==store.activeBytes(),"Local ID order or alias ownership was lost");
    std::ranges::reverse(both.objects);
    check(store.prepare(both,merged)->sameSelection(*merged),"Selection depends on object order");
}

template<class T> void put(std::string& bytes,size_t at,T value) {
    check(at<=bytes.size() && sizeof(T)<=bytes.size()-at,"Bad test offset");
    std::memcpy(bytes.data()+at,&value,sizeof(T));
}
void sign(std::string& index) {
    const auto digest=cc::Digest::compute(std::string_view(index).substr(0,index.size()-32));
    std::memcpy(index.data()+index.size()-32,digest.bytes.data(),32);
}

void plans() {
    Fixture f;
    const auto first=f.create();
    const fs::path extra="Source/Copy.gltf";
    write(f.directory/extra,change(model(),"Shape.bin","Extra.bin"));
    write(f.source/"Extra.bin",shape());
    auto shared=cc::Loader(2).addSource(f.recipe,extra,f.directory/"Paired.library.json",{},first);
    auto a=sc::Document::load(f.scene), b=a, c=a;
    a.objects[1].mesh=sc::Mesh{1,{1,1}};
    b.objects[1].mesh=sc::Mesh{2,{3,3}};
    c.objects[1].mesh=sc::Mesh{1,{2,2}};
    const auto index=f.root/"Game.cindex";
    const std::array files{f.root/"A.scene.json",f.root/"B.scene.json",f.root/"C.scene.json"};
    a.saveNew(files[0]);
    b.saveNew(files[1]);
    c.saveNew(files[2]);
    std::stop_source cancelled;
    cancelled.request_stop();
    const auto stop=cancelled.get_token();
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,files,stop); });
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,{}); });
    std::vector<fs::path> excess(130,files[0]);
    reject([&] { cc::StreamPack::saveGame(*shared,f.pack,index,excess); });
    check(!fs::exists(f.pack) && !fs::exists(index),"Failed game check wrote files");
    cc::StreamPack::saveGame(*shared,f.pack,index,files);
    const auto full=first->stats().payloadBytes;
    const auto layer=first->material(1)->data->bytes();
    const auto metadata=sizeof(cosmic::MeshRange)*first->mesh(1)->data->sections.size();
    auto store=cc::StreamPack::open(f.pack,index,full);
    reject([&] { store.plan(stop); });
    reject([&] { store.prepareTogether(stop); });
    reject([&] { store.verifyLevel(0,b); });
    reject([&] { store.verifyLevel(3,b); });
    store.verifyLevel(0,a);
    store.verifyLevel(1,b);
    store.verifyLevel(2,c);
    reject([&] { store.preloadedUsage(scene(2,{4,4})); });
    reject([&] { store.preloadedUsage(a,stop); });
    const auto subsetUsage=store.preloadedUsage(a);
    check(subsetUsage.residentBytes==full-layer && !subsetUsage.bytesRead && !subsetUsage.addedBytes(),
          "Unloaded asset validation overcounted or read payload");
    const auto plan=store.plan();
    reject([&] { (void)cc::StreamBudget(nullptr); });
    cc::StreamBudget budget(shared);
    check(budget.plan()==cc::StreamPlan{},"An empty estimate should have no cost");
    budget.add(a);
    const auto single=budget.plan();
    reject([&] { budget.add(b,stop); });
    reject([&] { budget.add(scene(100,{1,2})); });
    reject([&] { budget.plan(stop); });
    check(budget.plan()==single && single.levels==1 && single.entry==single.together &&
          single.entry.payload==full-layer && !single.first && !single.second && !single.uploadLevel,
          "The estimate changed after a failed addition");
    budget.add(b);
    budget.add(c);
    check(budget.plan()==plan && plan.first==0 && plan.second==2 && !plan.uploadLevel &&
          plan.entry==single.entry,"Editor and pack costs differ");
    check(plan.levels==3 && store.levelCount()==3 && plan.overlap==full &&
          plan.largest==cc::StreamCosts{full-layer,full-layer-metadata} &&
          plan.together==cc::StreamCosts{full,full-metadata} && plan.together==store.together() &&
          !store.peakBytes(),"Logical aliases double charged or loaded during planning");
    reject([&] { store.prepareLevel(3); });
    reject([&] { store.prepareLevel(1,{},stop); });
    {
        auto firstRoom=store.prepareLevel(1);
        auto direct=store.prepare(b,firstRoom);
        check(firstRoom->sameSelection(*direct) && !direct->usage().bytesRead &&
              firstRoom->usage().residentBytes==full-layer && store.activeBytes()==full-layer,
              "Resume loaded another level first");
        auto other=store.prepareLevel(2,firstRoom);
        check(other->usage().addedBytes()==layer && store.activeBytes()==full,
              "Registered preparation did not reuse the previous geometry");
        auto foreign=cc::StreamPack::open(f.pack,index,full);
        reject([&] { foreign.prepareLevel(0,firstRoom); });
    }
    check(!store.activeBytes(),"A registered scene leaked its payload");
    auto resident=store.prepareTogether();
    check(resident->usage().residentBytes==full && resident->meshes().size()==2 &&
          resident->materials().size()==3,"Unreferenced material included or missing alias");
    for (const auto* doc : {&a,&b,&c}) {
        auto subset=store.prepare(*doc,resident);
        check(!subset->usage().bytesRead && resident->contains(*subset) &&
              !subset->contains(*resident),"Resident group missed a logical selection");
    }
    auto small=cc::StreamPack::open(f.pack,index,full-1);
    reject([&] { small.prepareTogether(); });
    check(!small.peakBytes() && !resident->contains(*small.prepare(a)),"Directory identity mismatch");
    const auto bytes=read(index);
    auto bad=[&](size_t offset,auto value) {
        auto damaged=bytes;
        put(damaged,offset,value);
        sign(damaged);
        write(index,damaged);
        reject([&] { cc::StreamPack::open(f.pack,index,full); });
    };
    bad(bytes.size()-32-24-4,0u);
    bad(bytes.size()-32-24-4,130u);
    bad(bytes.size()-32-8,UINT64_MAX);
    write(index,bytes);
    excess.pop_back();
    auto longPack=f.root/"Long.cpack", longIndex=f.root/"Long.cindex";
    cc::StreamPack::saveGame(*shared,longPack,longIndex,excess);
    auto maximum=cc::StreamPack::open(longPack,longIndex,full-layer);
    const auto costs=maximum.plan();
    cc::StreamBudget many(shared);
    for (unsigned i=0;i<cc::StreamBudget::maxLevels;++i) many.add(a);
    reject([&] { many.add(a); });
    check(many.plan()==costs,"The maximum number of levels changed the estimate");
    check(costs.levels==129 && costs.largest==costs.together && costs.overlap==full-layer &&
          maximum.prepareTogether()->usage().residentBytes==full-layer,
          "The same selection repeated 129 times changed the footprint");
}

void parallel() {
    Fixture f;
    f.options.textureSize=512;
    const auto source=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    const auto size=source->stats().payloadBytes;
    auto store=cc::StreamPack::open(f.pack,index,size);
    const auto all=scene(1,{1,2});
    cosmic::WorkBatch workers(4);
    const auto original=read(f.pack);
    auto broken=original;
    broken[broken.size()-33]^=1;
    write(f.pack,broken);
    reject([&] { store.prepare(all,{},{},&workers); });
    check(!store.activeBytes() && store.peakBytes()==size,"A failed parallel load held a page");
    write(f.pack,original);

    // Request cancellation as soon as the reservation becomes observable.
    // Completion may legally win this race. Both outcomes must release all
    // charges and leave the same team usable for a fresh read.
    unsigned cancelled{};
    for (int i=0;i<8;++i) {
        std::stop_source stop;
        auto work=std::async(std::launch::async,[&] { return store.prepare(all,{},stop.get_token(),&workers); });
        while (!store.activeBytes() && work.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)
            std::this_thread::yield();
        stop.request_stop();
        try { check(work.get()->usage().residentBytes==size,"Short read during cancellation"); }
        catch (const std::runtime_error& issue) {
            check(std::string_view(issue.what())=="Content load cancelled","Wrong cancellation error");
            ++cancelled;
        }
        check(!store.activeBytes(),"Cancelling leaked a page");
    }
    const auto live=store.prepare(all,{},{},&workers);
    check(live->materials()[0].data->surface==source->material(1)->data->surface &&
          live->materials()[1].data->color==source->material(2)->data->color &&
          !store.prepare(all,live,{},&workers)->usage().bytesRead,"Parallel recovery changed pixels");
    std::cout << "Parallel cancellation won " << cancelled << " of 8 races. Full recovery passed.\n";

    // A speculative loader can overlap a foreground load without a second
    // helper team. Both keep independent page leases, including on failure.
    auto shared=cc::StreamPack::open(f.pack,index,2*size);
    cosmic::JobScheduler pool(4);
    cosmic::WorkBatch background(pool,cosmic::JobPriority::Background);
    cosmic::WorkBatch foreground(pool,cosmic::JobPriority::Normal);
    for (unsigned i=0;i<8;++i) {
        std::stop_source stop;
        auto loading=std::async(std::launch::async,[&] {
            return shared.prepare(all,{},stop.get_token(),&background);
        });
        if (i%2) stop.request_stop();
        const auto playing=shared.prepare(all,{},{},&foreground);
        try {
            auto next=loading.get();
            check(next->materials()[0].data->surface==live->materials()[0].data->surface &&
                  shared.activeBytes()==2*size,"Speculative load lost its lease or changed content");
        } catch (const std::runtime_error& issue) {
            check(stop.stop_requested() && std::string_view(issue.what())=="Content load cancelled",
                  "Unexpected speculative failure");
        }
        check(shared.activeBytes()==size && playing->materials()[1].data->color==live->materials()[1].data->color,
              "Concurrent cancellation corrupted the foreground lease");
    }
    check(!shared.activeBytes() && pool.stats().completed>=12 && pool.stats().peakHelpers<=3,
          "Page batches skipped the shared team or leaked leases");
}

void faults() {
    Fixture f;
    const auto source=f.create();
    const auto path=f.root/"Faults.cindex";
    cc::StreamPack::saveNew(*source,f.pack,path);
    const auto pack=read(f.pack), index=read(path);
    auto open=[&] { return cc::StreamPack::open(f.pack,path,source->stats().payloadBytes); };
    auto store=open();
    const auto a=scene(1,{1,1}), b=scene(1,{2,2});
    auto active=store.prepare(a);
    const auto held=store.activeBytes();
    // Corruption of the unselected last material is detected on demand.
    auto damaged=pack;
    damaged[damaged.size()-33]^=1;
    write(f.pack,damaged);
    auto other=open();
    check(other.prepare(a)->usage().residentBytes==held,"Read an unrelated layer");
    reject([&] { store.prepare(b,active); });
    check(store.activeBytes()==held && !store.prepare(a,active)->usage().bytesRead,"Bad page displaced good data");
    reject([&] { other.prepare(b); });
    check(!other.activeBytes(),"Partially read pages escaped after failure");
    damaged=pack;
    damaged.back()^=1;
    write(f.pack,damaged);
    reject(open);
    reject([&] { store.prepare(b,active); });
    write(f.pack,std::string_view(pack).substr(0,pack.size()-1));
    reject(open);
    reject([&] { store.prepare(b,active); });
    damaged=pack;
    damaged[22]^=1;
    write(f.pack,damaged);
    reject(open);
    write(f.pack,pack);
    check(store.prepare(b,active)->usage().addedBytes()>0,"Cannot recover after a failed read");

    // Re-sign impossible directory rows to exercise structural checks
    // independently of the directory checksum. First record follows the
    // 80 byte prefix and 4 byte count. Non-aliased records are 52 bytes.
    auto rejectIndex=[&](size_t offset,auto value) {
        auto image=index;
        put(image,offset,value);
        sign(image);
        write(path,image);
        reject(open);
    };
    rejectIndex(80,UINT32_MAX);
    rejectIndex(84,1u);
    rejectIndex(88,UINT64_MAX);
    rejectIndex(96,uint64_t(1));
    rejectIndex(96,UINT64_MAX);
    rejectIndex(136,UINT32_MAX);
    rejectIndex(144,uint64_t(0));
    rejectIndex(152,uint64_t(20));
    auto changed=index;
    changed.back()^=1;
    write(path,changed);
    reject(open);
    write(path,std::string_view(index).substr(0,index.size()-1));
    reject(open);
    write(path,index);
    check(open().packDigest()==store.packDigest() && store.activeBytes()==held,"Original identity was lost");
}
} // namespace

int main() {
    try {
        limits(0);
        limits(8);
        profiles();
        aliases();
        plans();
        parallel();
        faults();
        std::cout << "Indexed payloads passed eager byte equality, aliases, cancellation, 128 racing reads, "
                     "exact budgets, damaged data, malformed indexes and recovery.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
