#include "ContentFixture.hpp"
#include "CharacterFixture.hpp"
#include <Interop/Runtime.h>

#include <Platform/PublishFile.hpp>
#include <cstring>
#include <future>
#include <iostream>

namespace {
using namespace content_test;

void accept(int code) {
    if (code) throw std::runtime_error(cosmic_error());
}

using Owner = std::unique_ptr<CosmicRuntime,decltype(&cosmic_close)>;
using Pending = std::unique_ptr<CosmicLoad,decltype(&cosmic_load_close)>;
using Frozen = std::unique_ptr<CosmicSnapshot,decltype(&cosmic_snapshot_close)>;

Owner open(const Fixture& f) {
    CosmicRuntime* runtime{};
    accept(cosmic_open_library(cosmic::pathToUtf8(f.scene).c_str(),cosmic::pathToUtf8(f.recipe).c_str(),3,&runtime));
    return Owner(runtime,cosmic_close);
}

CosmicStamp stamp(const Owner& owner) {
    CosmicStatus status{};
    accept(cosmic_status(owner.get(),&status));
    return status.stamp;
}

// An authored child shares its controller's pose until a script detaches
// it. Automatic player/export budgets must leave one shared rest pose
// available for that operation, without charging each child a whole pose.
void playbackCapacity() {
    Fixture f;
    const auto source=f.root/"Instances.glb";
    write(source,character_test::instancedCharacter(true,true));
    cc::createProject(source,f.directory,f.options);
    auto scene=cosmic::scene::Document::load(f.scene);
    check(scene.objects.size()==4 && scene.objects.front().mesh,"Missing grouped animation");
    const auto controller=uint64_t(170);
    scene.objects.front().scripts={controller};
    auto inspect=[&](uint32_t configured,uint32_t minimum,uint32_t expected) {
        const auto path=f.root/"Placement.scene.json";
        write(path,scene.encode());
        CosmicRuntime* runtime{};
        accept(cosmic_open_character(cosmic::pathToUtf8(path).c_str(),cosmic::pathToUtf8(f.recipe).c_str(),
                                     nullptr,64ull<<20,1,configured,&runtime));
        Owner owner(runtime,cosmic_close);
        const auto revision=stamp(owner);
        uint32_t slots{};
        cc::CharacterEstimate current{};
        accept(cosmic_character_estimate(runtime,revision,&controller,1,nullptr,0,0,&current,&slots));
        check(slots==minimum && current.slots==minimum,"Authored pose minimum included a future detach");
        accept(cosmic_character_slots(runtime,revision,&controller,1,nullptr,0,&slots));
        check(slots==expected,"Player pose budget cannot support gameplay reparenting");
        CosmicSceneCopy* staged{};
        accept(cosmic_export_begin(runtime,revision,&staged));
        std::unique_ptr<CosmicSceneCopy,decltype(&cosmic_copy_close)> snapshot(staged,cosmic_copy_close);
        uint32_t done{};
        while (!done) accept(cosmic_copy_page(runtime,staged,&done));
        accept(cosmic_copy_character_scripts(staged,&controller,1,nullptr,0,1));
        accept(cosmic_copy_measure(staged,nullptr,0));
        cc::CharacterEstimate estimate{};
        uint32_t ordinal{};
        accept(cosmic_copy_character_estimate(staged,&estimate,&slots,&ordinal));
        check(!ordinal && estimate.slots==expected && estimate.controllers==current.controllers,
              "The exported player did not reserve the planned animation poses");
    };
    inspect(0,1,2);
    inspect(1,1,1); // The artist's explicit memory budget remains authoritative.
    scene.objects[1].transform.parent=0;
    inspect(0,2,2);
    for (auto& object:scene.objects) if (object.mesh) object.scripts={controller};
    inspect(0,3,3);
}

Pending load(const Owner& owner) {
    CosmicLoad* job{};
    accept(cosmic_load_begin(owner.get(),stamp(owner),&job));
    return Pending(job,cosmic_load_close);
}

CosmicSnapshotKey currentKey(const Owner& owner) {
    CosmicSnapshot* snapshot{};
    accept(cosmic_freeze(owner.get(),stamp(owner),&snapshot));
    Frozen frozen(snapshot,cosmic_snapshot_close);
    CosmicSnapshotKey key{};
    accept(cosmic_snapshot_key(snapshot,&key));
    return key;
}

using Assembly=std::unique_ptr<CosmicPrefab,decltype(&cosmic_prefab_close)>;

std::string encode(CosmicPrefab* value) {
    CosmicPrefabEncoding* buffer{};
    const uint8_t* bytes{};
    uint32_t length{};
    accept(cosmic_prefab_encode(value,&buffer,&bytes,&length));
    std::unique_ptr<CosmicPrefabEncoding,decltype(&cosmic_prefab_encoding_close)>
        owner(buffer,cosmic_prefab_encoding_close);
    return {reinterpret_cast<const char*>(bytes),length};
}

struct Publication {
    const Fixture& f;
    CosmicRuntime* runtime;
    fs::path stage;
    CosmicModelPreview info{};
    int calls{};
    bool refuse=true, protectedCall{};
    static int32_t apply(void* opaque) noexcept {
        auto& self=*static_cast<Publication*>(opaque);
        ++self.calls;
        CosmicStatus status{};
        self.protectedCall=cosmic_status(self.runtime,&status)!=0;
        if (self.refuse || !self.protectedCall) return 1;
        // Test callback. The authoring service also makes a verified
        // backup and uses a guarded, atomic replacement of the recipe.
        try {
            cosmic::platform::publishNewDirectory(self.stage,self.f.directory/self.stage.filename());
            write(self.f.recipe,{reinterpret_cast<const char*>(self.info.recipe),self.info.bytes});
            return 0;
        } catch (...) { return 1; }
    }
};

void models() {
    Fixture f;
    f.options.approximate=true;
    const auto lit=change(model(),R"("name":"Gold")",R"("name":"Gold","emissiveFactor":[1,0,0])");
    write(f.original,lit);
    const auto initial=f.create();
    check(initial->warnings().size()==1,"Expected a pre-existing approximation");
    const auto old=read(f.recipe), source=read(f.scene);
    auto owner=open(f), other=open(f);
    CosmicLibraryInfo assets{};
    accept(cosmic_library_info(owner.get(),&assets));
    check(assets.approximate && !assets.models && assets.warnings==1,"Missing model policy");
    const auto pending=f.root/"Pending";
    fs::create_directory(pending);
    auto file=cosmic::pathToUtf8(f.original);
    const char* meshes[]{"Panel"};
    CosmicModelRequest request{};
    request.file=file.c_str();
    request.name="Workshop";
    request.nameBytes=8;
    request.meshes=meshes;
    request.meshCount=1;
    request.hasScene=1;
    request.project[0]=23;
    request.id[0]=24;

    CosmicModelInfo metadata{};
    CosmicPrefab* raw{};
    Publication attempt{f,owner.get(),pending/"New"};
    check(cosmic_model_info(owner.get(),0,&metadata) &&
          cosmic_load_read_model(load(owner).get(),0,&raw) && !raw,"Unexpected existing model");
    auto fail=[&](auto edit) {
        auto candidate=load(owner);
        auto invalid=request;
        const auto place=cosmic::pathToUtf8(attempt.stage);
        invalid.stage=place.c_str();
        edit(invalid);
        check(cosmic_load_prepare_model(candidate.get(),&invalid,&attempt.info,&raw) &&
              !attempt.info.bytes && !raw && cosmic_load_commit_model(owner.get(),stamp(owner),candidate.get(),
              Publication::apply,&attempt),"Published a malformed request");
    };
    fail([](auto& r){r.meshes=nullptr;});
    fail([](auto& r){r.project[0]=0;});
    fail([](auto& r){r.id[0]=0;});
    fail([](auto& r){r.scene=9;});
    fail([](auto& r){r.nameBytes=0;});
    fail([](auto& r){r.hasScene=2;});
    fail([](auto& r){r.hasScene=0; r.scene=2;});
    fail([](auto& r){r.meshCount=65'537;});
    fail([](auto& r){r.file="Panel.gltf";});
    fail([](auto& r){r.stage="Pending";});
    check(fs::is_empty(pending) && !attempt.calls,"Invalid requests touched the project");

    auto ordinary=load(owner);
    accept(cosmic_load_prepare(ordinary.get()));
    CosmicModelBudget empty{1};
    check(cosmic_load_model_budget(ordinary.get(),&empty) && !empty.previousPayloadBytes,
          "A normal reload exposed a pending model budget");
    check(cosmic_load_commit_model(owner.get(),stamp(owner),ordinary.get(),Publication::apply,&attempt) &&
          !attempt.calls,"Model publisher used by normal reload");

    const auto prepare=[&](const Pending& job,const char* mount) {
        attempt.stage=pending/mount;
        const auto place=cosmic::pathToUtf8(attempt.stage);
        auto input=request;
        input.stage=place.c_str();
        CosmicPrefab* result{};
        accept(cosmic_load_prepare_model(job.get(),&input,&attempt.info,&result));
        CosmicModelBudget budget{};
        accept(cosmic_load_model_budget(job.get(),&budget));
        check(budget.previousPayloadBytes==assets.payloadBytes && budget.payloadBytes>=assets.payloadBytes &&
              budget.payloadBytes<=budget.cookedBytes && budget.resourceBytes<=budget.resourceCapacity &&
              budget.chartBytes<=budget.chartCapacity && budget.chartCapacity==cc::LoadStats::chartCapacity &&
              budget.resourceCapacity==cc::LoadStats::resourceCapacity && budget.geometryStreams &&
              budget.pixelStreams && cosmic_load_model_budget(job.get(),nullptr)!=0,
              "The proposed model did not report the candidate library's admission charges");
        return Assembly(result,cosmic_prefab_close);
    };
    const auto unedited=currentKey(owner);
    CosmicObject originalChild{};
    accept(cosmic_object(owner.get(),1,0,&originalChild));
    check(originalChild.parent==2 && std::string_view(originalChild.name)=="Child","Unexpected original node");
    const auto verify=[&](const Pending& job){
        return cosmic_load_verify_model(job.get(),reinterpret_cast<const uint8_t*>(old.data()),uint32_t(old.size()),
                                        attempt.info.recipe,attempt.info.bytes);
    };
    check(verify(ordinary),"Normal reload accepted model verification");
    auto stale=load(owner);
    auto worker=std::async(std::launch::async,[&]{return prepare(stale,"Stale");});
    accept(cosmic_rename(owner.get(),stamp(owner),1,"Hold"));
    auto detached=worker.get();
    accept(verify(stale));
    const auto rev=stamp(owner);
    check(cosmic_load_commit_model(owner.get(),rev,stale.get(),Publication::apply,&attempt) &&
          !attempt.calls,"Published stale request");
    const auto original=currentKey(owner);
    auto cancelled=load(owner);
    (void)prepare(cancelled,"Stopped");
    cosmic_load_cancel(cancelled.get());
    check(verify(cancelled),"Verified a cancelled model");
    check(cosmic_load_commit_model(owner.get(),rev,cancelled.get(),Publication::apply,&attempt) &&
          !attempt.calls,"Published cancelled request");

    auto denied=load(owner);
    auto preview=prepare(denied,"Denied");
    check(cosmic_load_commit_model(owner.get(),rev,denied.get(),Publication::apply,&attempt) &&
          !attempt.calls,"Published an unverified addition");
    accept(verify(denied));
    CosmicInstances placed{};
    CosmicPrefabPlacement copies[2]{};
    check(cosmic_instantiate(owner.get(),rev,request.project,preview.get(),copies,2,nullptr,0,nullptr,0,&placed),
          "Placed meshes before accepting them");
    check(cosmic_load_commit(owner.get(),rev,denied.get()) &&
          cosmic_load_commit_model(other.get(),stamp(other),denied.get(),Publication::apply,&attempt) &&
          cosmic_load_commit_model(owner.get(),rev,denied.get(),nullptr,&attempt) &&
          !attempt.calls,"Mixed commit paths or owner");
    check(cosmic_load_commit_model(owner.get(),rev,denied.get(),Publication::apply,&attempt) &&
          cosmic_load_commit_model(owner.get(),rev,denied.get(),Publication::apply,&attempt) &&
          attempt.calls==1 && attempt.protectedCall && stamp(owner).revision==rev.revision &&
          currentKey(owner).assets==original.assets && read(f.recipe)==old,
          "Publication failures were visible or addressable twice");
    check(cosmic_load_read_model(denied.get(),0,&raw) && !raw,"Reused a failed request");

    auto job=load(owner);
    auto assembly=prepare(job,"Rack");
    const auto& data=attempt.info;
    const auto* item=cosmic_prefab_info(assembly.get());
    check(data.bytes && data.digest && data.recipe && data.firstMesh==2 && data.meshes==1 &&
          data.firstMaterial==3 && data.materials==2 && data.files==3 && data.warnings==1 &&
          item && item->objects==3 && item->meshes==1 && !item->inputCount && item->id[0]==24 &&
          item->project[0]==23 && std::string_view(item->name)=="Workshop","Malformed assembly preview");
    const char* warning{};
    check(cosmic_load_model_warning(job.get(),1,&warning) && !warning,"Reported unrelated warnings");
    accept(cosmic_load_model_warning(job.get(),0,&warning));
    check(std::string_view(warning).find("emission")!=std::string_view::npos,"Lost approximation");
    check(cosmic_load_prepare(job.get()) && read(f.recipe)==old && !fs::exists(f.directory/"Rack"),
          "Preparation changed files or permitted reuse");
    const auto stagedShape=attempt.stage/"Shape.bin", currentImage=f.source/f.texture;
    const auto stampShape=fs::last_write_time(stagedShape), stampImage=fs::last_write_time(currentImage);
    const auto beforeImage=read(currentImage), beforeShape=read(stagedShape);
    accept(verify(job));
    write(stagedShape,shape(-7.f));
    fs::last_write_time(stagedShape,stampShape);
    check(verify(job) && cosmic_load_commit_model(owner.get(),rev,job.get(),Publication::apply,&attempt) &&
          attempt.calls==1,"Published a same-size, same-time staged replacement");
    write(stagedShape,beforeShape);
    write(currentImage,image(red));
    fs::last_write_time(currentImage,stampImage);
    check(verify(job),"Changed original dependency passed recheck");
    write(currentImage,beforeImage);
    const auto rogue=attempt.stage/"unrelated";
    fs::create_directory(rogue);
    check(verify(job),"Unexpected subdirectory ignored");
    fs::remove(rogue);
    write(rogue,"unrelated");
    check(verify(job),"Unexpected file ignored");
    fs::remove(rogue);
    auto changed=old;
    changed.back()='!';
    check(cosmic_load_verify_model(job.get(),reinterpret_cast<const uint8_t*>(changed.data()),uint32_t(changed.size()),
                                   data.recipe,data.bytes) &&
          cosmic_load_verify_model(job.get(),reinterpret_cast<const uint8_t*>(old.data()),uint32_t(old.size()),
                                   data.recipe,data.bytes-1),"Accepted unrelated recipe bytes");
    write(f.recipe,changed);
    check(verify(job),"Concurrent recipe write passed recheck");
    write(f.recipe,old);
    accept(verify(job));
    attempt.refuse=false;
    accept(cosmic_load_commit_model(owner.get(),rev,job.get(),Publication::apply,&attempt));
    check(cosmic_load_commit_model(owner.get(),stamp(owner),job.get(),Publication::apply,&attempt) &&
          attempt.calls==2 && attempt.protectedCall,"Unexpected publication count or reentry");
    check(verify(job),"Reverified a published model");
    const auto after=currentKey(owner);
    accept(cosmic_library_info(owner.get(),&assets));
    check(after.assets==original.assets+1 && std::ranges::equal(original.document,after.document) &&
          assets.models==1 && assets.warnings==2 && !std::memcmp(data.digest,assets.digest,32) &&
          read(f.recipe)==std::string_view(reinterpret_cast<const char*>(data.recipe),data.bytes) &&
          read(f.scene)==source,"Accepted model altered the authored scene or disagreed with preview");
    accept(cosmic_model_info(owner.get(),0,&metadata));
    check(metadata.id[0]==24 && metadata.project[0]==23 && metadata.objects==3 && metadata.hasScene &&
          metadata.scene==0 && metadata.meshes==1 && metadata.materials==2 && metadata.file==4 &&
          std::string_view(metadata.name)=="Workshop","Lost model metadata");
    job.reset();
    accept(cosmic_undo(owner.get(),stamp(owner))); // The earlier rename
    CosmicObject object{};
    accept(cosmic_object(owner.get(),1,0,&object));
    check(std::string_view(object.name)=="Child" && std::ranges::equal(currentKey(owner).document,unedited.document),
          "Publication discarded undo history");
    accept(cosmic_instantiate(owner.get(),stamp(owner),request.project,assembly.get(),copies,2,nullptr,0,nullptr,0,&placed));
    accept(cosmic_object(owner.get(),9,0,&object));
    check(placed.first==4 && placed.stride==3 && placed.count==2 && object.parent==8 &&
          object.components.mesh==2 && object.components.materials[1]==4 && object.world.m[12]==.125f,
          "Accepted hierarchy or defaults changed");
    accept(cosmic_undo(owner.get(),stamp(owner)));
    check(cosmic_object(owner.get(),4,0,&object),"Placement undo was incomplete");
    auto again=open(f);
    auto reading=load(again);
    again.reset();
    accept(cosmic_load_read_model(reading.get(),0,&raw));
    Assembly restored(raw,cosmic_prefab_close);
    check(cosmic_load_read_model(reading.get(),0,&raw) && !raw && cosmic_load_prepare(reading.get()),
          "Reused a detached model request");
    reading.reset();
    check(encode(restored.get())==encode(assembly.get()) && encode(detached.get())==encode(assembly.get()),
          "Detached hierarchy or retained data changed after reopening");
}

void cached() {
    Fixture f;
    const auto original = f.create();
    const auto scene = cosmic::pathToUtf8(f.scene), recipe = cosmic::pathToUtf8(f.recipe);
    const auto cache = cosmic::pathToUtf8(f.root/"Library");
    auto load = [&](uint32_t expected, bool writing) {
        CosmicRuntime* runtime{};
        accept(cosmic_open_library_cached(scene.c_str(),recipe.c_str(),cache.c_str(),3,&runtime));
        Owner guard(runtime,cosmic_close);
        CosmicLibraryInfo stats{};
        accept(cosmic_library_info(runtime,&stats));
        const auto bytes = original->stats().bytesRead + fs::file_size(f.recipe);
        // A changed buffer can be observed first by the streaming proof,
        // followed by a fresh selective conversion. Count both reads.
        check(stats.bytesRead >= bytes && stats.bytesRead <= 2*bytes &&
              (expected == COSMIC_CACHE_CHANGED || stats.bytesRead == bytes),
              "Missing or unexpected source traffic");
        check(!stats.packed && stats.cacheState == expected && !stats.cacheWriteFailed &&
              bool(stats.cacheWrittenBytes) == writing && bool(stats.cacheAcceptedBytes) == (expected != COSMIC_CACHE_EMPTY) &&
              stats.hashOnlyBytes <= stats.bytesRead,
              "Lost source or cache statistics in C API");
        if (expected == COSMIC_CACHE_HIT)
            check(!stats.chartsBaked && !stats.decodedImages && stats.reusedMeshes == 1 &&
                  stats.reusedMaterials == 2,"Cache discarded through native bridge");
    };
    load(COSMIC_CACHE_EMPTY,true);
    load(COSMIC_CACHE_HIT,false);
    write(f.source/f.texture,image(red));
    load(COSMIC_CACHE_CHANGED,true);
    load(COSMIC_CACHE_HIT,false);
    auto raw = open(f);
    CosmicLibraryInfo stats{};
    accept(cosmic_library_info(raw.get(),&stats));
    check(stats.cacheState == COSMIC_CACHE_DISABLED && !stats.cacheAcceptedBytes && !stats.cacheWrittenBytes &&
          !stats.cacheWriteFailed && stats.decodedImages == 3,"Unexpected default cache in C API");

    CosmicRuntime* next = raw.get();
    check(cosmic_open_library_cached(scene.c_str(),recipe.c_str(),nullptr,3,&next) && !next,"Missing cache path accepted");
    check(cosmic_open_library_cached(scene.c_str(),recipe.c_str(),cache.c_str(),0,&next) && !next,"No worker accepted");
    original->saveNew(f.pack);
    check(cosmic_open_library_cached(scene.c_str(),cosmic::pathToUtf8(f.pack).c_str(),cache.c_str(),3,&next)
          && !next,"Cached a runtime pack");
}

void playArtwork() {
    Fixture f;
    const auto initial=f.create();
    auto owner=open(f);
    const auto published=currentKey(owner);
    auto idle=[](void*,const CosmicCall*) -> int32_t { return 0; };
    accept(cosmic_play(owner.get(),stamp(owner),idle,nullptr));
    const auto before=currentKey(owner);
    const auto at=stamp(owner);
    write(f.source/f.texture,image(red));
    auto artwork=load(owner);
    accept(cosmic_load_prepare(artwork.get()));
    accept(cosmic_load_commit(owner.get(),at,artwork.get()));
    const auto preview=currentKey(owner);
    check(preview.assets!=before.assets && std::ranges::equal(preview.document,before.document) &&
          currentKey(owner).assets==preview.assets,"Play artwork invalidated the scene or reused a cached frame");
    CosmicLibraryInfo info{};
    accept(cosmic_library_info(owner.get(),&info));
    check(std::equal(initial->digest().bytes.begin(),initial->digest().bytes.end(),info.digest),
          "Play preview published a source revision");
    CosmicSnapshot* snapshot{};
    accept(cosmic_freeze(owner.get(),at,&snapshot));
    Frozen frozen(snapshot,cosmic_snapshot_close);
    accept(cosmic_stop(owner.get(),at));
    const auto restored=currentKey(owner);
    check(restored.assets!=preview.assets && std::ranges::equal(restored.document,published.document),
          "Restored project retained the preview key or changed authored data");
    const auto scene=f.root/"Preview.scene.json";
    accept(cosmic_write_snapshot(frozen.get(),cosmic::pathToUtf8(scene).c_str(),cosmic::pathToUtf8(f.pack).c_str()));
    check(std::ranges::equal(preview.document,cc::Digest::compute(read(scene)).bytes) &&
          cc::Library::open(f.pack)->digest()!=initial->digest(),
          "Stopping Play changed the frozen preview or its document identity");
}

void exercise() {
    Fixture f;
    const auto initial = f.create();
    auto first = open(f), second = open(f);
    // Resolve the accepted default slots inside the native transaction,
    // including the material reference budget and the rollback path.
    CosmicCreation rows[2]{};
    for (auto& row : rows) {
        row.parentIndex = UINT32_MAX;
        for (int i = 0; i < 16; i += 5) row.local.m[i] = 1;
        row.components.flags = COSMIC_CREATE_IMPORTED_MESH;
        row.components.mesh = 1;
    }
    rows[1].parentIndex = 0;
    const auto at = stamp(second);
    uint64_t id{};
    rows[1].components.mesh = 80;
    check(cosmic_create_batch(second.get(),at,rows,2,&id),"Accepted unknown imported mesh");
    rows[1].components.mesh = 1;
    rows[1].components.materialCount = 1;
    check(cosmic_create_batch(second.get(),at,rows,2,&id),"Accepted ambiguous material bindings");
    rows[1].components.materialCount = 0;
    accept(cosmic_create_batch(second.get(),at,rows,2,&id));
    CosmicObject item{};
    accept(cosmic_object(second.get(),id+1,0,&item));
    check(id == 4 && item.parent == id && item.components.flags == 4 && item.components.materialCount == 2 &&
          item.components.materials[0] == 1 && item.components.materials[1] == 2,"Incorrect imported defaults");
    accept(cosmic_undo(second.get(),stamp(second)));
    check(cosmic_object(second.get(),id+1,0,&item),"Imported group survived undo");
    accept(cosmic_redo(second.get(),stamp(second)));
    accept(cosmic_object(second.get(),id+1,0,&item));
    second = open(f);
    CosmicSnapshot* snapshot{};
    accept(cosmic_freeze(first.get(),stamp(first),&snapshot));
    Frozen frozen(snapshot,cosmic_snapshot_close);
    const auto original = currentKey(first);
    check(cosmic_snapshot_key(frozen.get(),nullptr),"Accepted null key output");

    auto stale = load(first);
    const auto edit = stamp(first);
    auto worker = std::async(std::launch::async,[&] { accept(cosmic_load_prepare(stale.get())); });
    accept(cosmic_select(first.get(),edit,1));
    worker.get();
    check(cosmic_load_commit(first.get(),edit,stale.get()) &&
          cosmic_load_commit(first.get(),stamp(first),stale.get()) &&
          cosmic_load_commit(second.get(),stamp(second),stale.get()),
          "Old request committed to a new edit or different session");

    auto cancelled = load(first);
    cosmic_load_cancel(cancelled.get());
    check(cosmic_load_prepare(cancelled.get()) && cosmic_load_commit(first.get(),stamp(first),cancelled.get()),
          "Cancelled request published");
    auto ready = load(first);
    accept(cosmic_load_prepare(ready.get()));
    cosmic_load_cancel(ready.get());
    check(cosmic_load_commit(first.get(),stamp(first),ready.get()),"Ready request ignored cancellation");
    for (unsigned i = 0; i < 24; ++i) {
        auto loading = load(first);
        auto reader = std::async(std::launch::async,[&] { return cosmic_load_prepare(loading.get()); });
        cosmic_load_cancel(loading.get());
        (void)reader.get();
        check(cosmic_load_commit(first.get(),stamp(first),loading.get()),"Concurrent cancel did not prevent commit");
    }
    check(stamp(first).revision == edit.revision+1,"Failed request changed edit history");
    const auto selected = currentKey(first);
    check(selected.assets == original.assets && std::ranges::equal(selected.document,original.document),
          "Selection or rejected load changed preview inputs");

    write(f.source/f.texture,image(red));
    auto a = load(first), b = load(first);
    accept(cosmic_load_prepare(a.get()));
    accept(cosmic_load_prepare(b.get()));
    const auto before = stamp(first);
    accept(cosmic_load_commit(first.get(),before,a.get()));
    const auto changed = currentKey(first);
    check(changed.assets != original.assets && std::ranges::equal(changed.document,original.document),
          "Lost asset identity when the document was unchanged");
    check(cosmic_load_commit(first.get(),before,b.get()) && cosmic_load_commit(first.get(),stamp(first),b.get()) &&
          cosmic_load_prepare(a.get()) && cosmic_load_commit(first.get(),stamp(first),a.get()),
          "Reused a load across revisions");
    CosmicLibraryInfo info{};
    accept(cosmic_library_info(first.get(),&info));
    check(info.reusedMaterials == 1 && info.reusedMeshes == 1 && info.decodedImages == 1 &&
          !info.chartsBaked && info.chartBytes > 0 && info.cookedBytes == initial->stats().cookedBytes &&
          !std::equal(initial->digest().bytes.begin(),initial->digest().bytes.end(),info.digest),
          "Wrong accepted library after commit");

    // Neither the worker nor the frozen world depends on a live session.
    auto orphan = load(first);
    first.reset();
    accept(cosmic_load_prepare(orphan.get()));
    check(cosmic_load_commit(second.get(),stamp(second),orphan.get()),"Adopted a foreign load");
    second.reset();
    write(f.source/f.texture,"partial image");
    const auto scene = f.root/"Frozen.scene.json";
    auto writing = std::async(std::launch::async,[&] {
        accept(cosmic_write_snapshot(frozen.get(),cosmic::pathToUtf8(scene).c_str(),cosmic::pathToUtf8(f.pack).c_str()));
    });
    CosmicSnapshotKey key{};
    accept(cosmic_snapshot_key(frozen.get(),&key));
    writing.get();
    check(key.assets == original.assets && std::ranges::equal(key.document,original.document) &&
          std::ranges::equal(key.document,cc::Digest::compute(read(scene)).bytes),"Snapshot key mismatch");
    frozen.reset();
    const auto pack = cc::Library::open(f.pack);
    check(pack->digest() == initial->digest() && pack->material(1)->data->color == initial->material(1)->data->color &&
          cosmic::scene::Document::load(scene).objects.size() == 3,"Frozen world observed subsequent writes");
}
} // namespace

int main() {
    try {
        playbackCapacity();
        cached();
        playArtwork();
        exercise();
        models();
        std::cout << "Model staging, publication, cancellation, placement and reopen passed\n";
        std::cout << "Concurrent prepare, stale commit, cancellation and closed-project snapshot passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

