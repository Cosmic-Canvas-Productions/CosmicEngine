#include "Runtime.h"
#ifdef COSMIC_STUDIO
#include "Viewport.hpp"
#include "Playback.hpp"
#include "Gamepads.hpp"
#include <Renderer/Lighting.hpp>
#include <Content/Revision.hpp>
#endif
#ifdef COSMIC_PLAYER
#include "PlayerScene.hpp"
#include "PlayerStream.hpp"
#endif
#include "Play.hpp"
#include "FieldBridge.h"
#include "PrefabBridge.h"
#include <Content/Character.hpp>
#include <Content/LevelAssets.hpp>
#include <Core/Paths.hpp>
#include <Core/ScratchArena.hpp>
#include <Core/Telemetry.hpp>
#include <Platform/PublishFile.hpp>
#include <Scene/SceneFile.hpp>
#include <Scene/VisualBoundsIndex.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace {
using namespace cosmic;
using namespace cosmic::scene;
static_assert(sizeof(CosmicComponents) == 48 && sizeof(CosmicObject) == 224);
static_assert(sizeof(CosmicScriptRule)==40 && offsetof(CosmicScriptRule,minimum)==16 &&
              offsetof(CosmicScriptRule,target)==32 && sizeof(CosmicScriptMigration)==32);
static_assert(uint32_t(ScriptRule::Kind::Boolean)==COSMIC_BOOL && uint32_t(ScriptRule::Kind::Integer)==COSMIC_INT &&
              uint32_t(ScriptRule::Kind::Float)==COSMIC_FLOAT && uint32_t(ScriptRule::Kind::Vector3)==COSMIC_VECTOR3 &&
              uint32_t(ScriptRule::Kind::Reference)==COSMIC_REFERENCE && uint32_t(ScriptRule::Kind::Text)==COSMIC_TEXT);
static_assert(sizeof(CosmicLogEntry) == 632 && offsetof(CosmicLogEntry,message) == 120);
static_assert(sizeof(CosmicProfilePage)==40 && offsetof(CosmicProfilePage,count)==32);
static_assert(sizeof(CosmicLogPage) == 32 && offsetof(CosmicLogPage,count) == 24);
static_assert(sizeof(CosmicCreation) == 176 && offsetof(CosmicCreation,body)==168);
static_assert(sizeof(CosmicBodyEdit)==96 && offsetof(CosmicBodyEdit,settings)==16);
static_assert(sizeof(CosmicSceneEnvironment)==220 && sizeof(EnvironmentSettings)==sizeof(CosmicSceneEnvironment) &&
              offsetof(EnvironmentSettings,sunLux)==offsetof(CosmicSceneEnvironment,sunLux) &&
              offsetof(EnvironmentSettings,ev100)==offsetof(CosmicSceneEnvironment,ev100) &&
              offsetof(EnvironmentSettings,toneMap)==offsetof(CosmicSceneEnvironment,toneMap) &&
              offsetof(EnvironmentSettings,fogColor)==offsetof(CosmicSceneEnvironment,fogColor) &&
              offsetof(EnvironmentSettings,metering)==offsetof(CosmicSceneEnvironment,metering) &&
              offsetof(EnvironmentSettings,shutter)==offsetof(CosmicSceneEnvironment,shutter));
static_assert(sizeof(CosmicFieldPatch) == 40 && offsetof(CosmicFieldPatch,reset) == 24);
static_assert(sizeof(CosmicFieldEdit) == 32 && offsetof(CosmicFieldEdit,fields) == 16);
static_assert(sizeof(CosmicSnapshotKey) == 40);
static_assert(sizeof(CosmicLevelInputs)==104 && offsetof(CosmicLevelInputs,spawns)==56 &&
              offsetof(CosmicLevelInputs,rowCount)==80);
static_assert(sizeof(CosmicLevelLimits)==64 && offsetof(CosmicLevelLimits,objects)==56);
static_assert(sizeof(CosmicLevelInfo)==88 && offsetof(CosmicLevelInfo,authored)==72);
static_assert(sizeof(CosmicModelRequest)==80 && offsetof(CosmicModelRequest,nameBytes)==44);
static_assert(sizeof(CosmicModelPreview)==56 && offsetof(CosmicModelPreview,firstMesh)==16);
static_assert(sizeof(CosmicModelInfo)==64 && offsetof(CosmicModelInfo,name)==32);
static_assert(uint32_t(content::CacheState::Disabled) == COSMIC_CACHE_DISABLED &&
              uint32_t(content::CacheState::Empty) == COSMIC_CACHE_EMPTY &&
              uint32_t(content::CacheState::Hit) == COSMIC_CACHE_HIT &&
              uint32_t(content::CacheState::Changed) == COSMIC_CACHE_CHANGED &&
              uint32_t(content::CacheState::Rejected) == COSMIC_CACHE_REJECTED &&
              uint32_t(content::CacheState::Unavailable) == COSMIC_CACHE_UNAVAILABLE);
static_assert(sizeof(CosmicLibraryInfo) == 144 && sizeof(CosmicSourceFile) == 24 && sizeof(CosmicOrigin) == 96);
static_assert(sizeof(CosmicTransform) == 80 && sizeof(CosmicStatus) == 48 && sizeof(CosmicAsset) == 32);
static_assert(sizeof(CosmicBounds)==32 && offsetof(CosmicBounds,objects)==24);
thread_local char failure[512]{};

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

int32_t protect(auto function) noexcept {
    try {
        function();
        return 0;
    } catch (const std::exception& error) {
        const auto text = error.what();
        const auto length = std::min(sizeof(failure)-1,std::strlen(text));
        std::memcpy(failure,text,length);
        failure[length] = 0;
    } catch (...) {
        constexpr char message[] = "Unknown engine error";
        std::memcpy(failure,message,sizeof(message));
    }
    return 1;
}

std::filesystem::path pathOf(const char* name) {
    require(name && *name,"Missing scene path");
    return pathFromUtf8(name);
}

Entity resolve(const Session& session, ObjectId id) {
    const auto entity = session.world().find(id);
    require(bool(entity),"No such scene object");
    return entity;
}

void readComponents(Object& object, const CosmicComponents& parts) {
    require(!(parts.flags & ~7u),"Invalid component flags");
    if (parts.flags & 4) {
        require(parts.materials && parts.materialCount && parts.materialCount <= 65'536,"Invalid material count");
        object.mesh.emplace();
        object.mesh->asset = parts.mesh;
        object.mesh->materials.assign(parts.materials,parts.materials+parts.materialCount);
    } else {
        require(!parts.mesh && !parts.materialCount,"Unexpected mesh data");
    }
    if (parts.flags & 1) object.camera = Camera{parts.fov};
    if (parts.flags & 2) object.light = scene::PointLight{{parts.red,parts.green,parts.blue},parts.range,parts.radius};
}

void validateInput(CosmicInput input) {
    require(input.horizontal >= -1 && input.horizontal <= 1 && input.vertical >= -1 && input.vertical <= 1,
            "Invalid input axis");
}

using managed::Play;

// The inspector can ask for the same branch in both its reference axes
// and its final rounded box frame. Cache successful exact reads only. A
// tick alone does not distinguish an edit from play or two asset sets.
struct BoundsQuery {
    uint64_t generation, components, tick, world, assets, target;
    uint32_t descendants;
    std::array<uint32_t,16> frame;
    bool operator==(const BoundsQuery&) const = default;
};

class RecentBounds {
    struct Entry { BoundsQuery key; CosmicBounds value; };
    std::array<Entry,4> history{};
    size_t cursor{};
public:
    const CosmicBounds* get(const BoundsQuery& key) const noexcept {
        for (const auto& entry : history)
            if (entry.key == key) return &entry.value;
        return nullptr;
    }
    void add(const BoundsQuery& key, const CosmicBounds& value) noexcept {
        history[cursor] = {key,value};
        cursor = (cursor+1)%history.size();
    }
};
} // namespace

struct CosmicRuntime {
    const std::chrono::steady_clock::time_point opened = std::chrono::steady_clock::now();
    // Allocate on first play. Keep entries through abort, stop and restart.
    // An inspector that only reads authored scenes needs no ring.
    TrackingResource storage;
    // Only the scene owner stages command arguments here. Session edits
    // copy durable values into the document and its own undo records.
    ScratchArena edits{Session::defaultHistoryBudget,64*1024};
    std::optional<DiagnosticLog> log;
    managed::TickProfiler profiler{&storage};
    // A prepared level or the viewport can outlive a project operation.
    // Share only the measurement sink, never a borrow of the world.
#ifdef COSMIC_PLAYER
    static constexpr size_t traceCapacity = trace::Recorder::maxCapacity;
#else
    static constexpr size_t traceCapacity = 8192;
#endif
    std::shared_ptr<trace::Recorder> telemetry = std::make_shared<trace::Recorder>(traceCapacity);
    Session session;
    std::unique_ptr<Play> play;
    const uint32_t workerLimit;
    bool busy{};
    const std::filesystem::path catalogPath;
    content::LibraryPtr library;
    content::CharacterPtr character;
    uint32_t characterSlots{};
    // The pair is immutable. Materialize the rest bounds only for editing
    // and finish before dispatching any parallel hierarchy queries.
    std::optional<Bounds> characterRest;
    const Bounds& restBounds() {
        if (!characterRest) characterRest=character->bounds();
        return *characterRest;
    }
#ifdef COSMIC_PLAYER
    std::unique_ptr<managed::PlayerStream> stream;
#endif
    uint64_t assetRevision{};
    RecentBounds bounds;
    VisualBoundsIndex index{&storage,workerLimit};
    CosmicRuntime(const std::filesystem::path& path, const char* catalog, uint32_t limit, bool imported = false,
                  const char* cache = nullptr)
        : session(Session::load(path)), workerLimit(limit),
          catalogPath(catalog ? std::filesystem::absolute(pathOf(catalog)) : std::filesystem::path{}) {
        if (imported) {
            content::Loader loader(std::min(8u,limit));
            library = cache ? loader.openCached(catalogPath,pathOf(cache)) : loader.open(catalogPath);
            session.setCatalog(session.revision(),library->catalog());
        } else if (catalog) session.setCatalog(session.revision(),AssetCatalog::load(catalogPath));
    }
    Session& current() { return play && play->level ? play->level->world() : session; }
    const Session& current() const { return play && play->level ? play->level->world() : session; }
    CosmicStamp stamp() const {
        const auto revision = current().revision();
        return {revision.generation,revision.edit,play ? play->loop.simulation().ticks() : 0};
    }
    void stop() {
        auto active = std::move(play);
        active->scripts.stop();
    }
    void abortPlay() noexcept {
        try { stop(); } catch (...) {} // Preserve the original script error.
    }
};

#ifdef COSMIC_PLAYER
namespace cosmic::managed {
scene::Session& playerScene(CosmicRuntime& owner) noexcept { return owner.current(); }
content::LibraryPtr playerLibrary(const CosmicRuntime& owner) noexcept { return owner.library; }
content::CharacterPtr playerCharacter(const CosmicRuntime& owner) noexcept { return owner.character; }
PlayerStream* playerStream(CosmicRuntime& owner) noexcept { return owner.stream.get(); }
TickProfiler& playerProfiler(CosmicRuntime& owner) noexcept { return owner.profiler; }
std::shared_ptr<trace::Recorder> playerRecorder(CosmicRuntime& owner) noexcept { return owner.telemetry; }
} // namespace cosmic::managed

static int32_t openIndexedPlayer(
    const char* path, const char* file, const char* index, uint64_t payload, uint64_t upload, uint64_t gpu,
    uint64_t preload, uint32_t workerLimit, uint32_t resumeOrdinal, CosmicRuntime** output, bool capture) noexcept {
    if (output) *output=nullptr;
    return protect([&] {
        require(output && workerLimit && workerLimit<=64 && payload && upload && gpu,"Invalid player stream limits");
        auto owner=std::make_unique<CosmicRuntime>(pathOf(path),nullptr,workerLimit);
        trace::Binding bound(*owner->telemetry);
        if (capture) owner->telemetry->configure(0,true);
        trace::Span open(trace::Kind::AssetOpen);
        auto pack=content::StreamPack::open(pathOf(file),pathOf(index),payload);
        owner->stream=std::make_unique<managed::PlayerStream>(owner->session,std::move(pack),upload,gpu,
                                                              preload,std::min(workerLimit,8u),resumeOrdinal);
        *output=owner.release();
    });
}

extern "C" __declspec(dllexport) int32_t cosmic_player_open_indexed_level(
    const char* path, const char* file, const char* index, uint64_t payload, uint64_t upload, uint64_t gpu,
    uint64_t preload, uint32_t workerLimit, uint32_t resumeOrdinal, CosmicRuntime** output) noexcept {
    return openIndexedPlayer(path,file,index,payload,upload,gpu,preload,workerLimit,resumeOrdinal,output,false);
}

extern "C" __declspec(dllexport) int32_t cosmic_player_trace_indexed_level(
    const char* path, const char* file, const char* index, uint64_t payload, uint64_t upload, uint64_t gpu,
    uint64_t preload, uint32_t workerLimit, uint32_t resumeOrdinal, CosmicRuntime** output) noexcept {
    return openIndexedPlayer(path,file,index,payload,upload,gpu,preload,workerLimit,resumeOrdinal,output,true);
}
#endif

struct CosmicLoad {
    std::filesystem::path path;
    unsigned workers{};
    CosmicStamp stamp{};
    content::LibraryPtr previous, candidate;
    std::shared_ptr<const AssetCatalog> prior;
    std::optional<CatalogChange> change;
    std::stop_source cancellation;
    std::string recipe;
    std::filesystem::path stagedMount;
    bool started{}, consumed{}, verified{};

    CosmicLoad(const CosmicRuntime& owner, CosmicStamp expected)
        : path(owner.catalogPath), workers(std::min(8u,owner.workerLimit)), stamp(expected),
          previous(owner.library), prior(owner.session.shareCatalog()) {
        require(!owner.character,"Reopen the character project to change its assets");
    }

    void start() {
        require(previous && !started,"Invalid or reused library request");
        started = true;
        require(!cancellation.stop_requested(),"Cancelled library request");
    }

    void ready(content::LibraryPtr next) {
        // Resolve compatibility and allocate the new immutable catalog
        // on the worker. A strict superset can be installed without
        // walking the live objects or retained undo and redo records.
        for (const auto& mesh : previous->meshes()) {
            const auto* after = next->mesh(mesh.id);
            require(!after || after->materials == mesh.materials,
                    "Mesh material layout changed. Use a new mesh ID for an incompatible layout");
        }
        change.emplace(prior,next->catalog());
        require(recipe.empty() || change->preservesBindings(),"Model addition changed existing assets");
        require(!cancellation.stop_requested(),"Cancelled library request");
        candidate = std::move(next);
    }

    void prepare() {
        start();
        ready(content::Library::open(path,previous,workers,cancellation.get_token()));
    }

    void prepareModel(const CosmicModelRequest& request, CosmicModelPreview& info, CosmicPrefab*& output) {
        start();
        require(request.hasScene<=1 && (request.hasScene || !request.scene) &&
                request.meshCount<=65'536 && (!request.meshCount || request.meshes) &&
                request.name && request.nameBytes && request.nameBytes<=Prefab::maxNameBytes,"Invalid model request");
        const auto file = pathOf(request.file);
        const auto stage = pathOf(request.stage);
        require(file.is_absolute() && stage.is_absolute(),"Use absolute model and staging paths");
        content::SourceSelection selection;
        if (request.hasScene) selection.scene = request.scene;
        auto& identity = selection.model.emplace();
        std::memcpy(identity.project.data(),request.project,16);
        std::memcpy(identity.id.data(),request.id,16);
        identity.name.assign(request.name,request.nameBytes);
        identity.validate();
        selection.meshes.reserve(request.meshCount);
        for (uint32_t i=0; i<request.meshCount; ++i) {
            const char* text=request.meshes[i];
            require(text && *text && std::strlen(text)<=1024,"Invalid selected mesh name");
            selection.meshes.emplace_back(text);
        }
        auto staged = content::Loader(workers).stageSource(path,previous,file,stage,selection,cancellation.get_token());
        auto assembly = std::make_unique<CosmicPrefab>(Prefab::fromModel(std::move(identity),std::move(staged.scene)));
        recipe = std::move(staged.recipe);
        stagedMount = stage;
        const auto meshes = previous->meshes().size(), layers = previous->materials().size();
        const auto& next = *staged.library;
        require(next.meshes().size()>meshes && next.materials().size()>layers &&
                next.files().size()>previous->files().size() && next.warnings().size()>=previous->warnings().size() &&
                next.models().size()==previous->models().size()+1 && !recipe.empty(),"Incomplete model import");
        ready(std::move(staged.library));
        info = {reinterpret_cast<const uint8_t*>(recipe.data()),next.digest().bytes.data(),
                next.meshes()[meshes].id,next.materials()[layers].id,uint32_t(recipe.size()),
                uint32_t(next.meshes().size()-meshes),uint32_t(next.materials().size()-layers),
                uint32_t(next.files().size()-previous->files().size()),
                uint32_t(next.warnings().size()-previous->warnings().size()),0};
        output = assembly.release();
    }

    void commit(CosmicRuntime& owner, const std::function<void()>& publish = {}) {
        const auto now = owner.stamp();
        require(now.generation == stamp.generation && now.revision == stamp.revision && now.tick == stamp.tick &&
                !owner.play && owner.library == previous && candidate && change && !consumed &&
                !cancellation.stop_requested(),"Stale or incomplete library request");
        require(bool(publish)==!recipe.empty(),"Expected the matching library commit operation");
        require(!publish || verified,"Verify model files before committing the addition");
        consumed = true;
        owner.session.installCatalog(owner.session.revision(),*change,publish);
        // Keep both libraries alive until close, outside the critical
        // section. The caller can still copy views from the preview.
        owner.library = candidate;
        ++owner.assetRevision;
    }
};

struct CosmicSceneLoad { SceneLoad plan; };
struct CosmicLevel {
    managed::PreparedPlay plan;
    std::shared_ptr<trace::Recorder> telemetry;
    trace::Ids ids;
    std::optional<uint32_t> characterSlots{};
#ifdef COSMIC_PLAYER
    std::optional<managed::PlayerStream::Request> request{};
#endif
};
// The immutable provider is retained by reference. Replacing the catalog
// or unloading a project cannot change a completed copy in another thread.
struct SnapshotAssets {
    content::LibraryPtr library;
    content::CharacterPtr character;
    std::shared_ptr<const AssetCatalog> catalog;
    explicit SnapshotAssets(const CosmicRuntime& owner) : library(owner.library),character(owner.character) {
        if (!library) catalog = owner.session.shareCatalog();
        require(library || catalog,"A project snapshot requires an asset catalog");
    }
    void write(const std::filesystem::path& file, std::stop_token stop = {}) const {
        require(!stop.stop_requested(),"Asset write cancelled");
        if (library) library->saveNew(file,stop);
        else catalog->saveNew(file);
    }
};

struct CosmicSceneCopy {
    SceneCopy plan;
    std::string bytes;
    std::optional<SnapshotAssets> assets;
    std::unique_ptr<content::StreamBudget> estimate;
    bool measuredLive{};
    std::stop_source cancellation{std::nostopstate};

    explicit CosmicSceneCopy(const Session& scene) : plan(scene) {}
    explicit CosmicSceneCopy(const CosmicRuntime& owner)
        : plan(owner.session), assets(std::in_place,owner), cancellation() {}
};

struct CosmicSnapshot {
    Document document;
    SnapshotAssets resources;
    const uint64_t assetRevision;
    mutable std::once_flag serialized;
    mutable std::string json;

    explicit CosmicSnapshot(const CosmicRuntime& owner)
        : document(owner.current().snapshot()), resources(owner), assetRevision(owner.assetRevision) {}

    // Both the comparison and a subsequent render use these exact bytes.
    // Serialize outside the owner lock, at most once per frozen scene.
    const std::string& encoded() const {
        std::call_once(serialized,[this] { json = document.encode(); });
        return json;
    }

    void write(const char* scene, const char* assets) const {
        const auto snapshotFile = pathOf(scene);
        const auto assetsFile = pathOf(assets);
        platform::writeNew(snapshotFile,encoded());
        resources.write(assetsFile);
    }
};

namespace {
std::vector<ScriptRule> readRules(const CosmicScriptRule* rules, uint32_t count) {
    require(rules || !count,"Missing script rules");
    std::vector<ScriptRule> schema;
    schema.reserve(count);
    for (uint32_t i=0; i<count; ++i) {
        const auto& v = rules[i];
        require(!v.reserved,"Reserved script rule data");
        schema.push_back({v.script,v.field,ScriptRule::Kind(v.kind),v.minimum,v.maximum,v.target});
    }
    return schema;
}

int32_t accessScene(CosmicRuntime* owner, auto operation) noexcept {
    return protect([&] {
        require(owner && !owner->busy,"Invalid or recursive scene call");
        owner->busy = true;
        struct Guard { bool& busy; ~Guard() { busy = false; } } guard{owner->busy};
        const auto sink = owner->telemetry;
        const auto parent = trace::current();
        const auto stamp = owner->stamp();
        trace::Ids ids = parent.recorder == sink.get() ? parent.ids : trace::Ids{};
        ids.world = stamp.generation;
        ids.tick = stamp.tick;
        trace::Binding binding(*sink,ids);
        operation(owner->current());
    });
}

void requireStamp(const CosmicRuntime& owner, CosmicStamp stamp) {
    const auto current=owner.stamp();
    require(stamp.generation==current.generation && stamp.revision==current.revision &&
            stamp.tick==current.tick,"Stale scene revision");
}

int32_t command(CosmicRuntime* owner, CosmicStamp stamp, auto operation) noexcept {
    return accessScene(owner,[&](Session& session) {
        requireStamp(*owner,stamp);
        operation(session);
        // Stop and level activation can replace or destroy the previous session.
        owner->index.follow(owner->current());
    });
}

template<class Record>
int32_t changeFields(CosmicRuntime* owner, CosmicStamp stamp, const Record* edits, uint32_t count) {
    constexpr bool patch = std::is_same_v<Record,CosmicFieldPatch>;
    using Change = std::conditional_t<patch,ScriptFieldPatch,ScriptFieldEdit>;
    return command(owner,stamp,[&](Session& session) {
        require(edits && count && count <= 1024,"Expected 1 to 1024 component edits");
        const std::span batch(edits,count);
        size_t total = 0;
        for (const auto& edit : batch) {
            require(edit.fieldCount <= ScriptFields::maxPerScript &&
                    (edit.fields || !edit.fieldCount),"Invalid script field list");
            if constexpr (patch) {
                require(edit.resetCount <= ScriptFields::maxPerScript - edit.fieldCount &&
                        (edit.reset || !edit.resetCount) && (edit.resetCount || edit.fieldCount),
                        "Invalid script field patch");
            } else require(!edit.reserved,"Invalid script field list");
            total += edit.fieldCount;
        }
        // All views remain stable. Only text needs its own payload.
        std::pmr::vector<ScriptField> values{&owner->edits};
        values.reserve(total);
        std::pmr::vector<Change> changes{&owner->edits};
        changes.reserve(count);
        for (const auto& edit : batch) {
            const auto first = values.size();
            for (const auto& field : std::span(edit.fields,edit.fieldCount))
                values.push_back(managed::readField(field));
            const auto entity = resolve(session,edit.object);
            const auto fields = std::span<const ScriptField>(values).subspan(first);
            if constexpr (patch) changes.push_back({entity,edit.script,fields,{edit.reset,edit.resetCount}});
            else changes.push_back({entity,edit.script,fields});
        }
        if constexpr (patch) session.patchScriptFieldsBatch(session.revision(),changes);
        else session.setScriptFieldsBatch(session.revision(),changes);
    });
}
} // namespace

#ifdef COSMIC_STUDIO
namespace {
CosmicOutlineItem outlineRow(const cosmic::scene::Object& object) {
    const auto flags = (object.camera ? 1u : 0u) | (object.light ? 2u : 0u) |
        (object.mesh ? 4u : 0u) | (object.scripts.empty() ? 0u : 8u) | (object.body ? 16u : 0u);
    return {object.transform.id,object.transform.parent,object.name.c_str(),uint32_t(object.name.size()),flags};
}

void outlinePage(const Document& scene, uint32_t offset, CosmicOutlineItem* output, uint32_t count) {
    const auto& objects = scene.objects;
    require(output && count && count<=256 && offset<=objects.size() && count<=objects.size()-offset,
            "Invalid outline range");
    for (size_t i=0; i<count; ++i) output[i] = outlineRow(objects[offset+i]);
}
} // namespace

#endif

extern "C" {

uint32_t cosmic_version() { return COSMIC_SCRIPT_VERSION; }
uint32_t cosmic_script_options() { return COSMIC_IDLE_FIXED; }
const char* cosmic_error() { return failure; }

#ifdef COSMIC_STUDIO
static_assert(sizeof(CosmicViewRequest)==64 && sizeof(CosmicViewFrame)==80);

int32_t cosmic_studio_branches(CosmicRuntime* owner, CosmicStamp stamp, const uint64_t* roots,
                             uint32_t count, uint32_t copy, uint64_t* results) {
    return command(owner,stamp,[&](Session& session) {
        require(roots && count && count<=1024 && copy<=1 && (!copy || results),"Invalid branch selection");
        std::vector<Entity> entities;
        entities.reserve(count);
        for (const auto root : std::span(roots,count)) entities.push_back(resolve(session,root));
        const auto added=session.editBranches(session.revision(),entities,copy!=0);
        if (copy) std::ranges::copy(added,results);
    });
}

int32_t cosmic_studio_assets(CosmicRuntime* owner, CosmicViewSource** output) {
    if (output) *output=nullptr;
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing asset snapshot destination");
        auto source=std::make_unique<CosmicViewSource>();
        source->catalog=session.shareCatalog();
        source->library=owner->library;
        source->character=owner->character;
        *output=source.release();
    });
}

int32_t cosmic_studio_pose(CosmicViewSource* source,const void* frame,CosmicStudioBone* bones,uint32_t count) {
    return protect([&] {
        require(source && source->character && frame && bones,"Missing character preview data");
        const auto& rig=source->character->rig();
        const auto nodes=rig.nodes();
        require(count==nodes.size(),"Rig changed during preview");
        content::CharacterFrame sample{};
        std::memcpy(&sample,frame,sizeof(sample));
        require(sample.loops<=3 && sample.mix>=0 && sample.mix<=1,"Invalid fade or wrap");
        const auto cursor=[&](uint32_t clip,uint64_t tick,bool loop) {
            return rig.atTick(clip,tick,120,loop ? animation::Wrap::Loop : animation::Wrap::Clamp);
        };
        if (!source->skeleton) source->skeleton=std::make_unique<animation::Pose>(rig);
        auto& solver=*source->skeleton;
        solver.sample(cursor(sample.firstClip,sample.firstTick,(sample.loops&1)!=0),
                      cursor(sample.secondClip,sample.secondTick,(sample.loops&2)!=0),sample.mix);
        const auto models=solver.models();
        for (size_t i=0;i<nodes.size();++i) {
            const auto v=models[i][3];
            const auto& node=nodes[i];
            bones[i]={v.x,v.y,v.z,node.parent,node.name.data(),uint32_t(node.name.size()),0};
        }
        for (const auto& joint:rig.joints()) bones[joint.node].joint=1;
    });
}

int32_t cosmic_studio_thumbnail(const CosmicViewSource* source, uint64_t mesh, uint64_t material,
        uint32_t side, float yaw, float pitch, uint32_t* bgra, uint32_t count) {
    return protect([&] {
        require(source && bgra && (mesh || material) && side>=32 && side<=512 && count==side*side &&
                std::isfinite(yaw) && std::isfinite(pitch),"Invalid thumbnail request");
        source->thumbnail(mesh,material,side,yaw,pitch,{bgra,count});
    });
}

static_assert(sizeof(CosmicSurfaceProfile)==16 && sizeof(content::SurfaceProfile)==16 &&
              offsetof(content::SurfaceProfile,weight)==offsetof(CosmicSurfaceProfile,weight) &&
              offsetof(content::SurfaceProfile,ior)==offsetof(CosmicSurfaceProfile,ior) &&
              offsetof(content::SurfaceProfile,opticalDepth)==offsetof(CosmicSurfaceProfile,opticalDepth));

int32_t cosmic_studio_surface(const CosmicViewSource* source,uint64_t mesh,uint32_t side,
        float yaw,float pitch,uint32_t* bgra,uint32_t count,const uint8_t* color,const uint8_t* surface,
        uint32_t bytes,uint32_t textureSide,float cutoff) {
    const auto solid=std::bit_cast<CosmicSurfaceProfile>(content::SurfaceProfile{});
    return cosmic_studio_surface_v2(source,mesh,side,yaw,pitch,bgra,count,color,surface,bytes,textureSide,cutoff,
                                   &solid,sizeof(solid));
}

int32_t cosmic_studio_surface_v2(const CosmicViewSource* source,uint64_t mesh,uint32_t side,
        float yaw,float pitch,uint32_t* bgra,uint32_t count,const uint8_t* color,const uint8_t* surface,
        uint32_t bytes,uint32_t textureSide,float cutoff,const CosmicSurfaceProfile* data,uint32_t profileBytes) {
    return protect([&] {
        require(data && profileBytes==sizeof(*data),"Missing graph surface profile");
        const auto profile=std::bit_cast<content::SurfaceProfile>(*data);
        require(source && bgra && side>=32 && side<=512 && count==side*side &&
                std::isfinite(yaw) && std::isfinite(pitch) && profile.valid(cutoff,false) &&
                color && surface && textureSide>=4 && textureSide<=4096 && bytes==textureSide*textureSide*4,
                "Invalid graph preview request");
        source->thumbnail(mesh,0,side,yaw,pitch,{bgra,count},{color,bytes},{surface,bytes},textureSide,cutoff,profile);
    });
}

int32_t cosmic_studio_read_surface(const CosmicViewSource* source,uint64_t id,uint8_t* color,
        uint8_t* surface,uint32_t bytes,float* cutoff) {
    CosmicSurfaceProfile profile{};
    return cosmic_studio_read_surface_v2(source,id,color,surface,bytes,cutoff,&profile,sizeof(profile));
}

int32_t cosmic_studio_read_surface_v2(const CosmicViewSource* source,uint64_t id,uint8_t* color,
        uint8_t* surface,uint32_t bytes,float* cutoff,CosmicSurfaceProfile* profile,uint32_t profileBytes) {
    return protect([&] {
        require(source && source->library && cutoff && profile && profileBytes==sizeof(*profile),"Choose an imported library material");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        const auto& pixels=*material->data;
        if (color || surface || bytes) {
            require(color && surface && pixels.color.size()==bytes && pixels.surface.size()==bytes,
                    "Material texture dimensions changed");
            std::ranges::copy(pixels.color,color);
            std::ranges::copy(pixels.surface,surface);
        }
        *profile=std::bit_cast<CosmicSurfaceProfile>(pixels.profile);
        *cutoff=pixels.cutoff;
    });
}

int32_t cosmic_studio_material_check(const uint32_t* code,uint32_t words,uint32_t side,
        const float* inputs,uint32_t inputCount,float* results,uint32_t outputCount,uint32_t validation) {
    return protect([&] {
        require(code && words>=5 && words<=262144 && *code==0x07230203 && side>=8 && side<=256 &&
                inputs && inputCount>=4 && inputCount<=16*side*side*4 && results && outputCount==12*side*side,
                "Invalid material comparison");
        cosmicStudioMaterialCheck({code,words},side,{inputs,inputCount},{results,outputCount},validation!=0);
    });
}

int32_t cosmic_studio_prepare_revision(CosmicLoad* load, const uint8_t* prior, uint32_t priorBytes,
        const uint8_t* recipe, uint32_t recipeBytes, uint8_t* digest) {
    return protect([&] {
        require(load && prior && recipe && recipeBytes && recipeBytes<=8*1024*1024 && digest,
                "Missing library revision");
        load->start();
        const auto files=load->previous->files();
        require(!files.empty() && files.front().size==priorBytes &&
                content::Digest::compute({reinterpret_cast<const char*>(prior),priorBytes})==files.front().digest,
                "The saved recipe changed. Reload assets before editing it");
        load->recipe.assign(reinterpret_cast<const char*>(recipe),recipeBytes);
        auto revision=content::prepareRevision(load->path,load->recipe,load->previous,load->workers,
                                                load->cancellation.get_token());
        const auto previous=load->previous->models(),next=revision->models();
        require(previous.size()==next.size(),"The number of reusable models changed");
        for (size_t i=0;i<previous.size();++i)
            require(previous[i].info==next[i].info,"Model identity changed during editing");
        load->ready(std::move(revision));
        std::memcpy(digest,load->candidate->digest().bytes.data(),32);
    });
}

int32_t cosmic_studio_verify_revision(CosmicLoad* load) {
    return protect([&] {
        require(load && !load->consumed && !load->recipe.empty() && load->candidate && load->stagedMount.empty(),
                "Incomplete library revision");
        load->verified=false;
        content::verifyRevision(load->path,load->candidate,load->workers,load->cancellation.get_token());
        load->verified=true;
    });
}

int32_t cosmic_view_create(uint32_t flags, const char* cache, const char* application, CosmicViewport** output) {
    return protect([&] {
        require(application && *application && output,"Missing application directory or view destination");
        *output = new CosmicViewport(flags,cache ? pathOf(cache) : std::filesystem::path{},pathOf(application));
    });
}

static int32_t syncViewport(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* gesture,
                            const CosmicViewMotion* animation, uint64_t gameOrigin, bool timeline, CosmicViewSource** source) {
    static_assert(sizeof(CosmicViewDrag)==96 && sizeof(CosmicViewMotion)==40 && sizeof(content::CharacterFrame)==48);
    return accessScene(owner,[&](Session& session) {
        require(view && source && gesture,"Missing viewport input or source destination");
        require(bool(owner->character)==bool(animation),"Animation inputs must match the character project");
        const auto stamp=owner->stamp();
        *source=view->sync(session,owner->library,stamp,*gesture,owner->character,animation,gameOrigin,timeline).release();
        view->observe(owner->telemetry,stamp);
    });
}

int32_t cosmic_view_sync_game(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* gesture,
                              const CosmicViewMotion* animation, uint64_t gameOrigin, CosmicViewSource** source) {
    return syncViewport(owner,view,gesture,animation,gameOrigin,false,source);
}

int32_t cosmic_view_sync_pose(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* pose,
                              const CosmicViewMotion* animation, CosmicViewSource** source) {
    return syncViewport(owner,view,pose,animation,0,true,source);
}

int32_t cosmic_view_sync(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* gesture,
                         CosmicViewSource** source) {
    return cosmic_view_sync_game(owner,view,gesture,nullptr,0,source);
}

int32_t cosmic_view_sync_motion(CosmicRuntime* owner,CosmicViewport* view,const CosmicViewDrag* gesture,
                                const CosmicViewMotion* animation,CosmicViewSource** source) {
    if (!animation) return protect([] { require(false,"Missing character viewport input"); });
    return cosmic_view_sync_game(owner,view,gesture,animation,0,source);
}

int32_t cosmic_view_ui(CosmicViewport* view,const void* commands,uint32_t count,const void* text,uint32_t units) {
    return protect([&] {
        require(view,"Missing UI viewport");
        view->overlay.assign(commands,count,text,units);
    });
}

int32_t cosmic_view_build(CosmicViewport* view, const CosmicViewSource* source, uint32_t width, uint32_t height) {
    return protect([&] {
        require(view && source,"Missing view or source");
        trace::Binding binding(view->observation(false));
        view->build(*source,{width,height});
    });
}

void cosmic_view_release(CosmicViewSource* source) { delete source; }

int32_t cosmic_view_preview_lighting_v2(CosmicViewport* view, CosmicStamp stamp,
                                        const CosmicSceneEnvironment* settings, uint32_t bytes) {
    return protect([&] {
        require(view && settings,"Missing lighting preview");
        require(bytes==sizeof(*settings),"Mismatched scene lighting layout");
        view->previewLighting(stamp,std::bit_cast<EnvironmentSettings>(*settings));
    });
}

int32_t cosmic_view_draw(CosmicViewport* view, const CosmicViewRequest* request, uint32_t* pixels,
                         uint32_t count, CosmicViewFrame* output) {
    return protect([&] {
        require(view && request && pixels && output,"Missing display buffer or view arguments");
        trace::Binding binding(view->observation(true));
        trace::Span render(trace::Kind::Render);
        *output = view->draw(*request,{pixels,count});
    });
}

int32_t cosmic_view_draw_mapped(CosmicViewport* view, const CosmicViewRequest* request, const uint32_t** pixels,
                                uint32_t count, CosmicViewFrame* output) {
    if (pixels) *pixels = nullptr;
    return protect([&] {
        require(view && request && pixels && output && uint64_t(request->width)*request->height == count,
                "Invalid mapped display arguments");
        trace::Binding binding(view->observation(true));
        trace::Span render(trace::Kind::Render);
        std::span<const uint32_t> mapped;
        *output = view->draw(*request,{},&mapped);
        require(mapped.size()==count,"Mismatched display dimensions");
        *pixels = mapped.data();
    });
}

int32_t cosmic_view_retain_display(CosmicViewport* view, uint32_t* retained) {
    return protect([&] {
        require(view && retained,"Missing display reservation arguments");
        *retained = uint32_t(view->retainDisplay());
    });
}

int32_t cosmic_view_exclude(CosmicViewport* view, const uint64_t* ids, uint32_t count) {
    return protect([&] {
        require(view && (!count || ids),"Missing viewport filter");
        view->exclude({ids,count});
    });
}

int32_t cosmic_view_box(CosmicViewport* view, float left, float top, float right, float bottom,
                        uint64_t* ids, uint32_t capacity, uint32_t* count) {
    return protect([&] {
        require(view && ids && capacity && count,"Invalid viewport box");
        *count=view->box({left,top,right,bottom},{ids,capacity});
    });
}

int32_t cosmic_view_pick_display(CosmicViewport* view, float u, float v, uint64_t* object) {
    return protect([&] {
        require(view && object,"Invalid display selection request");
        *object=view->pickDisplay(u,v);
    });
}

int32_t cosmic_view_point(CosmicViewport* view, uint32_t nearest, CosmicViewPoint* output) {
    return protect([&] {
        require(view && output && nearest<=1,"Invalid viewport point request");
        *output=view->point(nearest!=0);
    });
}

int32_t cosmic_view_canvas_stats(CosmicViewport* view,CosmicCanvasStats* output,uint32_t bytes) {
    return protect([&] {
        require(view && output && bytes==sizeof(CosmicCanvasStats),"Invalid canvas statistics buffer");
        *output=view->canvasStats();
    });
}

int32_t cosmic_view_exposure(CosmicViewport* view,CosmicViewExposure* output,uint32_t bytes) {
    return protect([&] {
        require(view && output && bytes==sizeof(*output),"Invalid viewport exposure destination");
        *output=view->readings().exposure;
    });
}

int32_t cosmic_view_save_reference(CosmicViewport* view,const char* filename,uint32_t samples) {
    return protect([&] {
        require(view && filename && *filename,"Invalid viewport EXR request");
        view->saveReference(filename,samples);
    });
}

int32_t cosmic_view_readings(CosmicViewport* view,CosmicViewReadings* output,uint32_t bytes) {
    return protect([&] {
        require(view && output && bytes==sizeof(*output),"Invalid viewport readings destination");
        *output=view->readings();
    });
}

int32_t cosmic_view_timings(CosmicViewport* view, uint32_t enabled) {
    return protect([&] {
        require(view && enabled<=1,"Invalid viewport timing request");
        view->timings(enabled!=0);
    });
}

int32_t cosmic_view_blackbody(float kelvin, float rgb[3]) {
    return protect([&] {
        require(rgb,"Missing light color destination");
        const auto color=cosmic::blackbody(kelvin);
        rgb[0]=color.x;
        rgb[1]=color.y;
        rgb[2]=color.z;
    });
}

int32_t cosmic_view_quality(CosmicViewport* view, uint32_t quality, uint32_t* applied) {
    return protect([&] {
        require(view && applied,"Invalid viewport quality request");
        *applied = view->quality(quality);
    });
}

int32_t cosmic_view_stats(CosmicViewport* view, CosmicViewStats* output) {
    return protect([&] {
        require(view && output,"Missing viewport statistics destination");
        *output = view->statistics();
    });
}

int32_t cosmic_view_profile(CosmicViewport* view, CosmicViewProfile* output, uint32_t bytes) {
    return protect([&] {
        // Older Studio clients know the prefix through the GPU pass breakdown.
        constexpr auto previous = offsetof(CosmicViewProfile,preparationMs);
        require(view && output && (bytes==sizeof(*output) || bytes==previous),"Invalid viewport profile destination");
        const auto profile = view->profile();
        std::memcpy(output,&profile,bytes);
    });
}

void cosmic_view_close(CosmicViewport* view) { delete view; }
uint32_t cosmic_view_errors() { return cosmic::Renderer::validationErrors(); }

static_assert(sizeof(CosmicOutlineItem)==32 && sizeof(CosmicSceneVersions)==32);

int32_t cosmic_studio_versions(CosmicRuntime* owner, CosmicSceneVersions* output) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing editor version destination");
        *output = {owner->session.documentState(),owner->session.authoredLastId(),session.outlineRevision(),owner->assetRevision};
    });
}

int32_t cosmic_studio_outline(CosmicRuntime* owner, uint32_t offset, CosmicOutlineItem* output, uint32_t count) {
    return accessScene(owner,[&](Session& session) {
        outlinePage(session.document(),offset,output,count);
    });
}

int32_t cosmic_studio_outline_candidate(CosmicSceneLoad* load, uint32_t offset, CosmicOutlineItem* output,
                                        uint32_t count) {
    return protect([&] {
        require(load,"Missing scene load");
        outlinePage(load->plan.document(),offset,output,count);
    });
}

int32_t cosmic_studio_outline_level(CosmicLevel* load, uint32_t offset, CosmicOutlineItem* output,
                                   uint32_t count) {
    return protect([&] {
        require(load,"Missing level load");
        outlinePage(load->plan.document(),offset,output,count);
    });
}

int32_t cosmic_studio_outline_patch(CosmicRuntime* owner, uint64_t since, CosmicOutlineRange* output,
                                    uint32_t capacity, uint32_t* count) {
    return accessScene(owner,[&](Session& session) {
        require(output && capacity && count,"Invalid outline patch destination");
        std::array<Session::OutlineRange,Session::maxOutlinePatches> changes;
        const auto size=session.outlinePatch(since,std::span(changes).first(std::min<size_t>(capacity,changes.size())));
        if (size)
            for (size_t i=0;i<*size;++i) {
                const auto& change=changes[i];
                output[i]={change.first,change.removed,change.inserted};
            }
        *count=size ? uint32_t(*size) : UINT32_MAX;
    });
}

int32_t cosmic_studio_outline_range(CosmicRuntime* owner, uint64_t since, CosmicOutlineRange* output) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Invalid outline range destination");
        Session::OutlineRange range{};
        session.outlineRange(since,range);
        *output = {range.first,range.removed,range.inserted};
    });
}

int32_t cosmic_studio_outline_changes(CosmicRuntime* owner, uint64_t since, CosmicOutlineItem* output,
                                      uint32_t capacity, uint32_t* count) {
    return accessScene(owner,[&](Session& session) {
        require(output && capacity && count,"Invalid outline change destination");
        std::array<uint32_t,Session::maxOutlineChanges> slots;
        const auto size = session.outlineChanges(since,std::span(slots).first(std::min<size_t>(capacity,slots.size())));
        const auto& objects = session.document().objects;
        for (size_t i=0;i<size;++i) output[i] = outlineRow(objects.at(slots[i]));
        *count = uint32_t(size);
    });
}

int32_t cosmic_studio_clock(const CosmicStudioKey* keys, uint32_t count, CosmicStudioClock** output) {
    return protect([&] {
        require(output && (!count || keys) && count <= 65536,"Invalid Studio key bindings");
        *output = new CosmicStudioClock({keys,count});
    });
}

void cosmic_studio_key(CosmicStudioClock* clock, uint32_t source, int32_t down) {
    if (clock) clock->key(source,down != 0);
}

int32_t cosmic_studio_controllers(CosmicStudioControllers** output) {
    return protect([&] {
        require(output,"Missing Studio controller destination");
        *output = new CosmicStudioControllers();
    });
}

void cosmic_studio_read_pad(CosmicStudioControllers* controllers, CosmicStudioPad* output) {
    if (output) *output = controllers ? controllers->read() : CosmicStudioPad{};
}

void cosmic_studio_close_controllers(CosmicStudioControllers* controllers) { delete controllers; }

void cosmic_studio_pad(CosmicStudioClock* clock, CosmicStudioPad state) { if (clock) clock->pad(state); }

void cosmic_studio_cancel(CosmicStudioClock* clock) { if (clock) clock->cancel(); }

int32_t cosmic_studio_plan(CosmicStudioClock* clock, int64_t nanoseconds, CosmicStudioBatch* output) {
    return protect([&] {
        require(output && clock && nanoseconds >= 0,"Invalid Studio elapsed time");
        *output = clock->plan(nanoseconds);
    });
}

void cosmic_studio_destroy(CosmicStudioClock* clock) { delete clock; }
#endif

int32_t cosmic_open(const char* path, const char* catalog, uint32_t workerLimit, CosmicRuntime** output) {
    return protect([&] {
        require(output,"Missing scene output");
        *output = nullptr;
        require(workerLimit && workerLimit <= 64,"Invalid scene worker limit");
        *output = new CosmicRuntime(pathOf(path),catalog,workerLimit);
    });
}

static int32_t openLibrary(const char* path, const char* library, const char* directory,
                           uint32_t workerLimit, CosmicRuntime** output) {
    return protect([&] {
        require(output,"Missing scene output");
        *output = nullptr;
        require(library && *library && workerLimit && workerLimit <= 64,"Invalid scene library or worker limit");
        require(!directory || *directory,"Expected a private cache folder");
        *output = new CosmicRuntime(pathOf(path),library,workerLimit,true,directory);
    });
}

int32_t cosmic_open_library(const char* path, const char* library, uint32_t workerLimit, CosmicRuntime** output) {
    return openLibrary(path,library,nullptr,workerLimit,output);
}

int32_t cosmic_open_character(const char* path,const char* model,const char* motion,
                              uint64_t motionLimit,uint32_t workers,uint32_t slots,CosmicRuntime** output) {
    if (output) *output=nullptr;
    return protect([&] {
        require(output && model && *model && motion && *motion && workers && workers<=64 && slots<=4096,
                "Invalid character project, motion file, worker count or slot capacity");
        auto owner=std::make_unique<CosmicRuntime>(pathOf(path),model,workers,true);
        owner->character=content::Character::openMotion(owner->library,pathOf(motion),motionLimit);
        owner->characterSlots=slots;
        *output=owner.release();
    });
}

int32_t cosmic_character_check(CosmicRuntime* owner,CosmicStamp stamp,const uint64_t* scripts,uint32_t count) {
    return command(owner,stamp,[&](Session& active) {
        require(owner->character && count<=Document::maxObjects && bool(scripts)==bool(count),
                "Invalid character script definitions");
        content::Character::requiredSlots(active.document(),{scripts,count},owner->characterSlots);
    });
}

int32_t cosmic_character_info(CosmicRuntime* owner,CosmicCharacterInfo* output) {
    static_assert(sizeof(CosmicCharacterInfo)==40);
    return accessScene(owner,[&](Session&) {
        require(output,"Missing character info destination");
        *output={};
        if (!owner->character) return;
        const auto& asset=*owner->character;
        const auto& rig=asset.rig();
        *output={asset.library()->meshes().front().id,asset.motionBytes(),rig.poseBytes(),
                 uint32_t(rig.nodes().size()),uint32_t(rig.joints().size()),uint32_t(rig.clips().size()),owner->characterSlots};
    });
}

int32_t cosmic_character_bounds(CosmicRuntime* owner,uint32_t clip,double seconds,CosmicBounds* output) {
    return accessScene(owner,[&](Session&) {
        require(owner->character && output,"Character motion required");
        const auto box=clip==animation::none && seconds==0 ? owner->restBounds() :
            owner->character->bounds({clip,seconds});
        *output={{box.lower.x,box.lower.y,box.lower.z},{box.upper.x,box.upper.y,box.upper.z},1,1};
    });
}

int32_t cosmic_character_clip(CosmicRuntime* owner,uint32_t index,CosmicCharacterClip* output) {
    static_assert(sizeof(CosmicCharacterClip)==24);
    return accessScene(owner,[&](Session&) {
        require(owner->character && output,"Character motion required");
        const auto& rig=owner->character->rig();
        require(index<rig.clips().size(),"Unknown animation clip");
        const auto& clip=rig.clips()[index];
        *output={clip.name.c_str(),rig.duration(index),uint32_t(clip.channels.size()),0};
    });
}

int32_t cosmic_open_library_cached(const char* path, const char* library, const char* directory,
                                   uint32_t workerLimit, CosmicRuntime** output) {
    return openLibrary(path,library,directory ? directory : "",workerLimit,output);
}

void cosmic_close(CosmicRuntime* owner) {
    // Managed disposal calls stop explicitly. A finalizer must never
    // invoke user code or call back into a possibly unloaded assembly.
    delete owner;
}

int32_t cosmic_set_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t version, uint32_t mode, uint32_t clear) {
    return accessScene(owner,[&](Session&) {
        requireStamp(*owner,stamp);
        owner->profiler.configure(version,mode,clear);
    });
}

int32_t cosmic_read_profile(CosmicRuntime* owner, uint64_t after, CosmicTickSample* entries,
                            uint32_t capacity, CosmicProfilePage* output) {
    return accessScene(owner,[&](Session&) {
        require(output && capacity<=COSMIC_PROFILE_PAGE && (!capacity || entries),"Invalid profile page");
        *output=owner->profiler.read(after,{entries,capacity});
    });
}

int32_t cosmic_read_memory(CosmicRuntime* owner, uint32_t size, CosmicMemory* output) {
    return accessScene(owner,[&](Session& session) {
        require(output && size==sizeof(CosmicMemory),"Invalid memory snapshot");
        const auto tracked=owner->storage.stats();
        const auto scratch=owner->edits.stats();
        const auto trace=owner->telemetry->memory();
        const auto& gpu=trace.device;
        const auto now=owner->telemetry->nowNs();
        uint64_t payload=owner->library ? owner->library->stats().payloadBytes : 0;
        uint64_t active{},peak{},limit{};
#ifdef COSMIC_PLAYER
        if (owner->stream) {
            payload=owner->stream->payloadBytes();
            const auto& store=owner->stream->store();
            active=store.activeBytes();
            peak=store.peakBytes();
            limit=store.payloadLimit();
        }
#endif
        *output={owner->stamp().generation,session.world().size(),tracked.bytes,tracked.peakBytes,
                 tracked.allocations,tracked.totalAllocations,tracked.failures,
                 scratch.liveBytes,scratch.peakLive,scratch.reservedBytes,owner->edits.limit(),
                 scratch.requests,scratch.upstreamAllocations,scratch.failures,
                 session.historyBytes(),session.historyLimit(),trace.traceBytes,payload,active,peak,limit,
                 gpu.submission,gpu.world,gpu.submission && now>=gpu.atNs ? now-gpu.atNs : 0,
                 gpu.allocated,gpu.reserved,gpu.limit,gpu.driverLocal,gpu.driverBudget,gpu.reportsBudget,gpu.frameLeases};
    });
}

int32_t cosmic_read_telemetry(CosmicRuntime* owner, uint64_t session, uint64_t after,
                              uint32_t limit, uint8_t* output, uint32_t capacity, uint32_t* written) {
    if (written) *written = 0;
    return accessScene(owner,[&](Session&) {
        require(written && output && limit <= 64,"Invalid telemetry page");
        require((!session && !after) || owner->telemetry->session() == session,"Stale telemetry cursor");
        auto text = trace::json(*owner->telemetry,after,limit);
        require(text.size() <= capacity,"Telemetry output is too small");
        std::memcpy(output,text.data(),text.size());
        *written = uint32_t(text.size());
    });
}

int32_t cosmic_set_telemetry(CosmicRuntime* owner, uint64_t session, uint64_t version,
                             uint32_t enabled, uint32_t clear) {
    return accessScene(owner,[&](Session&) {
        require(owner->telemetry->session() == session,"Stale telemetry session");
        require(enabled <= 1 && clear <= 1,"Invalid telemetry options");
        owner->telemetry->configure(version,enabled != 0,clear != 0);
    });
}

int32_t cosmic_read_log(CosmicRuntime* owner, uint64_t after, CosmicLogEntry* entries,
                        uint32_t capacity, CosmicLogPage* output) {
    return accessScene(owner,[&](Session&) {
        require(output && capacity<=COSMIC_LOG_PAGE && (!capacity || entries),"Invalid diagnostic page");
        if (!owner->log) {
            *output = {after,0,0,0,0};
            return;
        }
        // Every operation on a project is serialized. No script can append
        // while we read, so a small scratch block can serve an entire page.
        // Empty polls and single-event reads avoid clearing a 20 KiB array.
        // Convert outside the log lock and never expose stale string tails.
        std::array<LogRecord,4> buffer;
        uint32_t copied{};
        LogPage page;
        uint64_t missed{};
        do {
            const auto count = std::min<size_t>(buffer.size(),capacity-copied);
            page = owner->log->readInto(after,std::span(buffer).first(count));
            missed += page.missed;
            for (size_t i=0; i<page.count; ++i) {
                const auto& v = buffer[i];
                const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(v.timestamp-owner->opened);
                const auto& src = v.source;
                auto& out = entries[copied++];
                out = {};
                out.sequence = v.sequence;
                out.nanoseconds = uint64_t(elapsed.count());
                out.generation = src.generation;
                out.tick = src.tick;
                out.object = src.object;
                out.script = src.script;
                out.phase = uint32_t(src.phase);
                out.severity = uint32_t(v.severity);
                if (v.truncated) out.flags |= COSMIC_LOG_TRUNCATED;
                if (src.failed) out.flags |= COSMIC_LOG_FAILURE;
                out.categoryBytes = uint32_t(v.category().size());
                out.messageBytes = uint32_t(v.message().size());
                std::memcpy(out.category,v.category().data(),out.categoryBytes);
                std::memcpy(out.message,v.message().data(),out.messageBytes);
            }
            after = page.next;
        } while (copied < capacity && after < page.latest);
        *output = {after,page.latest,missed,copied,0};
    });
}

int32_t cosmic_status(CosmicRuntime* owner, CosmicStatus* output) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing scene status output");
        const auto* catalog = session.catalog();
        const auto flags = uint32_t(session.playing()) | (uint32_t(session.canUndo())<<1) |
                           (uint32_t(session.canRedo())<<2) | (uint32_t(catalog != nullptr)<<3) |
                           (uint32_t(owner->play && owner->play->level)<<4);
        *output = {owner->stamp(),session.selection(),session.world().size(),flags,
                   catalog ? uint32_t(catalog->entries().size()) : 0u,0};
    });
}

int32_t cosmic_asset(CosmicRuntime* owner, uint32_t index, CosmicAsset* output) {
    return accessScene(owner,[&](Session& session) {
        const auto* catalog = session.catalog();
        require(output && catalog && index < catalog->entries().size(),"Invalid catalog entry");
        const auto& asset = catalog->entries()[index];
        *output = {asset.id,asset.name.c_str(),asset.source.c_str(),asset.slots,uint32_t(asset.kind)};
    });
}

int32_t cosmic_asset_users(CosmicRuntime* owner, uint32_t kind, uint64_t id, uint32_t offset,
                           uint64_t* items, uint32_t capacity, uint32_t* written, uint32_t* next) {
    return accessScene(owner,[&](Session& session) {
        require(items && written && next,"Missing asset query storage");
        const auto page = assetUsers(session.document(),AssetKind(kind),id,offset,{items,capacity});
        *written = page.count;
        *next = page.next;
    });
}

int32_t cosmic_refresh_scripts(CosmicRuntime* owner, CosmicStamp stamp, const CosmicScriptRule* rules, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        session.refreshScripts(session.revision(),readRules(rules,count));
    });
}

int32_t cosmic_script_migration(CosmicRuntime* owner, CosmicScriptMigration* output) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing migration result destination");
        const auto report=session.scriptMigration();
        *output={report.objects,report.fields,report.historyValues,report.states};
    });
}

int32_t cosmic_scene_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneLoad** output) {
    return command(owner,stamp,[&](Session& scene) {
        require(output,"Missing scene load destination");
        *output = new CosmicSceneLoad{SceneLoad(scene,scene.revision())};
    });
}

int32_t cosmic_scene_prepare(CosmicSceneLoad* load, const uint8_t* data, uint32_t size,
                             const CosmicScriptRule* rules, uint32_t count, uint32_t validate, uint32_t* objects) {
    return protect([&] {
        require(load && data && size && objects && validate<=1 && (validate || !count),"Invalid scene load");
        const auto schema = readRules(rules,count);
        std::optional<std::span<const ScriptRule>> check;
        if (validate) check.emplace(schema);
        load->plan.prepare({reinterpret_cast<const char*>(data),size},check);
        *objects = load->plan.count();
    });
}

int32_t cosmic_scene_commit(CosmicRuntime* owner, CosmicSceneLoad* load) {
    return accessScene(owner,[&](Session& scene) {
        require(load,"Missing scene load");
        auto next = std::make_shared<trace::Recorder>(CosmicRuntime::traceCapacity);
        load->plan.commit(scene);
        owner->telemetry = std::move(next);
        owner->log.reset();
        owner->profiler.reset();
    });
}

void cosmic_scene_close(CosmicSceneLoad* load) { delete load; }

int32_t cosmic_require_game_view(CosmicRuntime* owner, CosmicStamp stamp) {
    return command(owner,stamp,[](Session& active) { (void)managed::playerCamera(active.document()); });
}

int32_t cosmic_level_begin(CosmicRuntime* owner, CosmicStamp stamp, const CosmicLevelLimits* limits,
                           CosmicLevel** output) {
    if (output) *output=nullptr;
    return command(owner,stamp,[&](Session& active) {
        const bool initial=limits && (limits->flags&COSMIC_LEVEL_INITIAL);
        require(output && (initial ? !owner->play : bool(owner->play)),
                initial ? "Initial loading requires edit mode" : "Level loading requires play");
        auto assets=owner->library ? owner->library->stats().payloadBytes : 0;
        if (owner->character) assets+=owner->character->motionBytes();
#ifdef COSMIC_PLAYER
        if (owner->stream) assets=owner->stream->payloadBytes();
#endif
        std::unique_ptr<CosmicLevel> level(new CosmicLevel{managed::PreparedPlay(active,owner->workerLimit,assets,limits),
                                                         owner->telemetry,trace::current().ids});
        if (owner->character) level->characterSlots=owner->characterSlots;
#ifdef COSMIC_PLAYER
        if (owner->stream) level->request.emplace(*owner->stream,limits ? limits->assetBytes : UINT64_MAX);
#endif
        *output=level.release();
    });
}

int32_t cosmic_level_prepare(CosmicLevel* load, const uint8_t* data, uint32_t size,
                             const CosmicScriptRule* rules, uint32_t count,
                             const CosmicPoolRule* pools, uint32_t poolCount, CosmicLevelInfo* info) {
    if (info) *info={};
    return protect([&] {
        require(load && data && size && info && count<=Document::maxObjects &&
                poolCount<=Document::maxObjects && bool(pools)==bool(poolCount),"Invalid level request");
        trace::Binding binding(*load->telemetry,load->ids);
        trace::Span prepare(trace::Kind::LevelPrepare,size);
        const auto schema=readRules(rules,count);
        *info=load->plan.prepare({reinterpret_cast<const char*>(data),size},schema,{pools,poolCount});
#ifdef COSMIC_PLAYER
        if (load->request) info->assetBytes=load->request->prepare(load->plan.document(),load->plan.token());
#endif
    });
}

int32_t cosmic_level_character(CosmicLevel* load,const uint64_t* scripts,uint32_t count) {
    return protect([&] {
        require(load && load->characterSlots && count<=Document::maxObjects && bool(scripts)==bool(count),
                "Invalid character level or controller types");
        content::Character::requiredSlots(load->plan.document(),{scripts,count},*load->characterSlots);
    });
}

int32_t cosmic_level_inputs(CosmicLevel* load, CosmicLevelInputs* view) {
    if (view) *view={};
    return protect([&] {
        require(load && view,"Invalid level view");
        *view=load->plan.inputs();
    });
}

void cosmic_level_cancel(CosmicLevel* load) {
    if (load) load->plan.cancel();
}

int32_t cosmic_level_activate(CosmicRuntime* owner, CosmicStamp stamp, CosmicLevel* load,
                              CosmicDispatch dispatch, void* context, uint32_t* previousFailed) {
    return command(owner,stamp,[&](Session& active) {
        require(load && dispatch && previousFailed,"Invalid level activation");
        trace::Span activate(trace::Kind::LevelActivate);
        if (!owner->play) {
            if (!owner->log) owner->log.emplace(256,&owner->storage);
            owner->index.releaseWorkers();
        }
        auto publish=[&]([[maybe_unused]] const Session& next) {
#ifdef COSMIC_PLAYER
            require(bool(owner->stream)==bool(load->request),"Level and runtime asset providers differ");
            if (owner->stream) owner->stream->commit(next,*load->request);
#endif
        };
        *previousFailed=uint32_t(load->plan.activate(owner->play,active,dispatch,context,*owner->log,
                                                    owner->profiler,publish));
    });
}

void cosmic_level_close(CosmicLevel* load) { delete load; }

int32_t cosmic_copy_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneCopy** output) {
    return command(owner,stamp,[&](Session&) {
        require(output,"Missing scene copy destination");
        *output = new CosmicSceneCopy(owner->session);
    });
}

int32_t cosmic_copy_page(CosmicRuntime* owner, CosmicSceneCopy* copy, uint32_t* done) {
    return accessScene(owner,[&](Session&) {
        require(copy && done,"Invalid scene copy");
        *done = copy->plan.append(owner->session) ? 1u : 0u;
    });
}

int32_t cosmic_copy_encode(CosmicSceneCopy* copy, const uint8_t** data, uint32_t* size) {
    return protect([&] {
        require(copy && data && size,"Invalid scene copy output");
        if (copy->bytes.empty()) copy->bytes = copy->plan.encode();
        *data = reinterpret_cast<const uint8_t*>(copy->bytes.data());
        *size = uint32_t(copy->bytes.size());
    });
}

int32_t cosmic_export_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneCopy** output) {
    if (output) *output = nullptr;
    return command(owner,stamp,[&](Session& scene) {
        require(output && !scene.playing(),"Stop play before exporting a game");
        *output = new CosmicSceneCopy(*owner);
    });
}

int32_t cosmic_copy_assets(CosmicSceneCopy* copy, const char* assets) {
    return protect([&] {
        require(copy && copy->assets && !copy->bytes.empty(),"Encode the complete export scene first");
        copy->assets->write(pathOf(assets),copy->cancellation.get_token());
    });
}

int32_t cosmic_copy_character(CosmicSceneCopy* copy,const char* assets,const char* motion) {
    return protect([&] {
        require(copy && copy->assets && copy->assets->character && !copy->bytes.empty(),"Expected a character snapshot");
        copy->assets->character->stageNew(pathOf(assets),pathOf(motion),copy->cancellation.get_token());
    });
}

int32_t cosmic_copy_indexed(CosmicSceneCopy* copy, const char* assets, const uint32_t* ids, uint32_t count) {
    return protect([&] {
        require(copy && copy->assets && copy->assets->library && !copy->assets->character && !copy->bytes.empty() && ids && count && count<=128,
                "Indexed export needs a complete game with a packed library and registered levels");
        const auto pack=pathOf(assets);
        const auto folder=pack.parent_path();
        std::vector<std::filesystem::path> files{folder/"Game.scene.json"};
        for (uint32_t i=0;i<count;++i) {
            require(ids[i] && ids[i]!=UINT32_MAX && std::find(ids,ids+i,ids[i])==ids+i,"Invalid export level ID");
            files.push_back(folder/"Levels"/(std::to_string(ids[i])+".scene.json"));
        }
        content::StreamPack::saveGame(*copy->assets->library,pack,folder/"Game.cindex",files,
                                      copy->cancellation.get_token());
    });
}

int32_t cosmic_copy_measure(CosmicSceneCopy* copy, const uint8_t* data, uint32_t size) {
    return protect([&] {
        require(copy && copy->plan.complete() && copy->assets && copy->assets->library &&
                bool(data)==bool(size) && size<=64u*1024*1024,"Invalid level measurement");
        const auto token=copy->cancellation.get_token();
        require(!token.stop_requested(),"Level measurement cancelled");
        if (!copy->estimate) copy->estimate=std::make_unique<content::StreamBudget>(copy->assets->library);
        if (!data) {
            require(!copy->measuredLive,"The edited scene has already been measured");
            copy->estimate->add(copy->plan.document(),token);
            copy->measuredLive=true;
        } else {
            const auto document=Document::decode({reinterpret_cast<const char*>(data),size});
            copy->estimate->add(document,token);
        }
    });
}

int32_t cosmic_copy_costs(CosmicSceneCopy* copy, CosmicStreamCosts* output) {
    static_assert(sizeof(CosmicStreamCosts)==64);
    if (output) *output={};
    return protect([&] {
        require(copy && output && copy->estimate && copy->measuredLive,"Estimate the live scene first");
        const auto plan=copy->estimate->plan(copy->cancellation.get_token());
        *output={plan.entry.payload,plan.largest.payload,plan.largest.upload,plan.overlap,
                 plan.together.payload,plan.together.upload,plan.levels,plan.first,plan.second,plan.uploadLevel};
    });
}

void cosmic_copy_cancel(CosmicSceneCopy* copy) {
    if (copy) copy->cancellation.request_stop();
}

void cosmic_copy_close(CosmicSceneCopy* copy) { delete copy; }

int32_t cosmic_reload_assets(CosmicRuntime* owner, CosmicStamp stamp) {
    return command(owner,stamp,[&](Session& session) {
        require(!owner->catalogPath.empty() && !session.playing(),"Reload requires a catalog and edit mode");
        if (owner->library) {
            CosmicLoad load(*owner,stamp);
            load.prepare();
            load.commit(*owner);
        } else {
            session.setCatalog(session.revision(),AssetCatalog::load(owner->catalogPath));
            ++owner->assetRevision;
        }
    });
}

int32_t cosmic_library_info(CosmicRuntime* owner, CosmicLibraryInfo* output) {
    return accessScene(owner,[&](Session&) {
        require(owner->library && output,"Project has no imported library");
        const auto& library = *owner->library;
        const auto& stats = library.stats();
        *output = {library.digest().bytes.data(),stats.bytesRead,uint32_t(library.files().size()),
                   uint32_t(library.warnings().size()),library.textureSize(),uint32_t(stats.packed),
                   stats.meshesReused,stats.materialsReused,stats.imagesDecoded,library.chartDensity(),
                   stats.chartBytes,stats.cookedBytes,stats.chartsBaked,0,stats.chartScratchPeak,stats.imageScratchPeak,
                   stats.payloadBytes,stats.geometryStreams,stats.pixelStreams,stats.hashOnlyBytes,
                   uint32_t(library.models().size()),uint32_t(library.approximate()),
                   uint32_t(stats.cache.state),uint32_t(stats.cache.writeFailed),
                   stats.cache.acceptedBytes,stats.cache.writtenBytes};
    });
}

int32_t cosmic_source_file(CosmicRuntime* owner, uint32_t index, CosmicSourceFile* output) {
    return accessScene(owner,[&](Session&) {
        require(output && owner->library && index < owner->library->files().size(),"Invalid library file");
        const auto& file = owner->library->files()[index];
        *output = {file.path.c_str(),file.digest.bytes.data(),file.size};
    });
}

int32_t cosmic_library_warning(CosmicRuntime* owner, uint32_t index, const char** text) {
    return accessScene(owner,[&](Session&) {
        require(text && owner->library && index < owner->library->warnings().size(),"Invalid library warning");
        *text = owner->library->warnings()[index].c_str();
    });
}

int32_t cosmic_source_users(CosmicRuntime* owner, uint32_t index, const uint32_t** assets, uint32_t* count) {
    return accessScene(owner,[&](Session&) {
        require(assets && count && owner->library,"Project has no imported library");
        const auto users = owner->library->sourceUsers(index);
        *assets = users.data();
        *count = uint32_t(users.size());
    });
}

int32_t cosmic_origin(CosmicRuntime* owner, uint32_t kind, uint64_t id, CosmicOrigin* output) {
    return accessScene(owner,[&](Session&) {
        require(output && owner->library,"Project has no imported library");
        const auto* mesh = AssetKind(kind) == AssetKind::Mesh ? owner->library->mesh(id) : nullptr;
        const auto* paint = AssetKind(kind) == AssetKind::Material ? owner->library->material(id) : nullptr;
        require(mesh || paint,"No matching imported asset");
        const auto& origin = mesh ? mesh->origin : paint->origin;
        *output = {origin.inputs.bytes.data(),origin.files.data(),mesh ? mesh->materials.data() : nullptr,
                   uint32_t(origin.files.size()),mesh ? uint32_t(mesh->materials.size()) : 0u};
        if (mesh) {
            output->storageOwner = owner->library->meshes()[mesh->storage.owner].id;
            output->cookedBytes = mesh->cookedBytes();
            output->vertices = uint32_t(mesh->data->vertices.size());
            output->triangles = uint32_t(mesh->data->indices.size()/3);
            output->chartTexels = mesh->charts ? mesh->charts->texels : 0;
            for (int i = 0; i < 3; ++i) {
                output->lower[i] = mesh->bounds.lower[i];
                output->upper[i] = mesh->bounds.upper[i];
            }
        } else {
            output->storageOwner = owner->library->materials()[paint->storage.owner].id;
            output->cookedBytes = paint->data->bytes();
            output->cutoff = paint->data->cutoff;
            output->mode = paint->data->decal ? 2 : output->cutoff ? 1 : 0;
        }
    });
}

int32_t cosmic_load_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad** output) {
    if (output) *output = nullptr;
    return command(owner,stamp,[&](Session& session) {
        require(output && owner->library && !session.playing(),"Import requires a library and edit mode");
        *output = new CosmicLoad(*owner,stamp);
    });
}

int32_t cosmic_load_prepare(CosmicLoad* load) {
    return protect([&] {
        require(load,"Missing load request");
        load->prepare();
    });
}

int32_t cosmic_model_info(CosmicRuntime* owner, uint32_t index, CosmicModelInfo* output) {
    return accessScene(owner,[&](Session&) {
        require(owner->library && output && index<owner->library->models().size(),"Invalid model index");
        const auto& model=owner->library->models()[index];
        std::memcpy(output->project,model.info.project.data(),sizeof(output->project));
        std::memcpy(output->id,model.info.id.data(),sizeof(output->id));
        output->name=model.info.name.c_str();
        output->file=model.file;
        output->hasScene=uint32_t(model.sceneIndex.has_value());
        output->scene=model.sceneIndex.value_or(0);
        output->objects=model.objects;
        output->meshes=model.meshes;
        output->materials=model.materials;
    });
}

int32_t cosmic_load_read_model(CosmicLoad* load, uint32_t index, CosmicPrefab** assembly) {
    if (assembly) *assembly=nullptr;
    return protect([&] {
        require(load && assembly,"Missing model request or output");
        load->start();
        auto value=content::Loader(1).readModel(load->path,*load->previous,index,load->cancellation.get_token());
        *assembly=new CosmicPrefab(std::move(value));
    });
}

int32_t cosmic_load_prepare_model(CosmicLoad* load, const CosmicModelRequest* request,
                                  CosmicModelPreview* info, CosmicPrefab** assembly) {
    if (assembly) *assembly=nullptr;
    if (info) *info={};
    return protect([&] {
        require(load && request && info && assembly,"Missing model request or output");
        load->prepareModel(*request,*info,*assembly);
    });
}

int32_t cosmic_load_model_warning(const CosmicLoad* load, uint32_t index, const char** text) {
    if (text) *text=nullptr;
    return protect([&] {
        require(load && text && load->candidate && !load->recipe.empty(),"Missing prepared model");
        const auto warnings=load->candidate->warnings().subspan(load->previous->warnings().size());
        require(index<warnings.size(),"Invalid model warning");
        *text=warnings[index].c_str();
    });
}

int32_t cosmic_load_verify_model(CosmicLoad* load, const uint8_t* prior, uint32_t priorBytes,
                                const uint8_t* next, uint32_t nextBytes) {
    return protect([&] {
        require(load,"Missing model addition");
        load->verified=false;
        require(load->candidate && !load->consumed && !load->recipe.empty() && prior && next &&
                nextBytes==load->recipe.size() && !std::memcmp(next,load->recipe.data(),nextBytes),
                "Mismatched or incomplete prepared recipe");
        const auto& original=load->previous->files().front();
        require(priorBytes==original.size &&
                content::Digest::compute({reinterpret_cast<const char*>(prior),priorBytes})==original.digest,
                "The saved recipe changed. Review the project before adding the model");
        content::Loader(load->workers).verifyAddition(load->path,load->previous,load->candidate,
                                                     load->stagedMount,load->cancellation.get_token());
        load->verified=true;
    });
}

int32_t cosmic_load_commit_model(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad* load,
                                CosmicPublishModel publish, void* state) {
    return command(owner,stamp,[&](Session&) {
        require(load && publish,"Missing model or publication callback");
        load->commit(*owner,[&] { require(publish(state)==0,"Model publication failed"); });
    });
}

void cosmic_load_cancel(CosmicLoad* load) {
    if (load) load->cancellation.request_stop();
}

int32_t cosmic_load_commit(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad* load) {
    return command(owner,stamp,[&](Session&) {
        require(load,"Missing load request");
        load->commit(*owner);
    });
}

void cosmic_load_close(CosmicLoad* load) { delete load; }

int32_t cosmic_freeze(CosmicRuntime* owner, CosmicStamp stamp, CosmicSnapshot** output) {
    if (output) *output = nullptr;
    return command(owner,stamp,[&](Session&) {
        require(output,"Missing snapshot output");
        *output = new CosmicSnapshot(*owner);
    });
}

int32_t cosmic_snapshot_key(const CosmicSnapshot* snapshot, CosmicSnapshotKey* output) {
    return protect([&] {
        require(snapshot && output,"Missing snapshot or key output");
        const auto digest = content::Digest::compute(snapshot->encoded());
        output->assets = snapshot->assetRevision;
        std::ranges::copy(digest.bytes,output->document);
    });
}

int32_t cosmic_write_snapshot(CosmicSnapshot* snapshot, const char* scene, const char* assets) {
    return protect([&] {
        require(snapshot,"Missing project snapshot");
        snapshot->write(scene,assets);
    });
}

void cosmic_snapshot_close(CosmicSnapshot* snapshot) { delete snapshot; }

int32_t cosmic_snapshot(CosmicRuntime* owner, CosmicStamp stamp, const char* scene, const char* catalog) {
    return command(owner,stamp,[&](Session&) { CosmicSnapshot(*owner).write(scene,catalog); });
}

int32_t cosmic_spawn_index(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint32_t* index) {
    return accessScene(owner,[&](Session& session) {
        requireStamp(*owner,stamp);
        require(session.playing() && id && index,"Supply an object ID and destination while playing");
        const auto entity=resolve(session,id);
        const auto members=session.playMembership();
        *index=members.empty() ? Session::ordinarySlot : members[entity.slot];
    });
}

int32_t cosmic_object(CosmicRuntime* owner, uint64_t id, uint32_t slot, CosmicObject* output) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing object output");
        const auto& graph = session.world();
        const auto entity = id ? resolve(session,id) : graph.at(slot);
        const auto& object = session.document().objects[entity.slot];
        const auto parent = graph.parent(entity);
        CosmicComponents parts{};
        if (object.mesh) {
            parts.flags |= 4;
            parts.mesh = object.mesh->asset;
            parts.materialCount = uint32_t(object.mesh->materials.size());
            parts.materials = object.mesh->materials.data();
        }
        if (object.camera) {
            parts.flags |= 1;
            parts.fov = object.camera->verticalFovRadians;
        }
        if (object.light) {
            parts.flags |= 2;
            parts.red = object.light->intensity.x;
            parts.green = object.light->intensity.y;
            parts.blue = object.light->intensity.z;
            parts.range = object.light->range;
            parts.radius = object.light->radius;
        }
        const auto flags=session.visibilityFlags();
        *output = {graph.id(entity),parent ? graph.id(parent) : 0,parts,
                   uint32_t(object.scripts.size()),flags.empty() ? 0u : uint32_t(flags[entity.slot]),
                   std::bit_cast<CosmicMatrix>(graph.local(entity)),
                   std::bit_cast<CosmicMatrix>(graph.world(entity)),object.name.c_str(),object.scripts.data(),object.body.get()};
    });
}

int32_t cosmic_bounds(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint32_t descendants,
                      const CosmicMatrix* frame, CosmicBounds* output) {
    return command(owner,stamp,[&](Session& session) {
        require(output && descendants <= 1,"Invalid visual bounds request");
        const auto axes = frame ? std::bit_cast<glm::mat4>(*frame) : glm::mat4(1);
        const BoundsQuery key{stamp.generation,session.componentRevision(),stamp.tick,session.world().revision(),
                              owner->assetRevision,id,descendants,std::bit_cast<std::array<uint32_t,16>>(axes)};
        if (const auto* cached = owner->bounds.get(key)) {
            *output = *cached;
            return;
        }
        auto lookup = [&](AssetId asset) -> const Bounds* {
            if (owner->library) {
                if (owner->character && asset==content::Character::skinMesh) return &owner->restBounds();
                const auto* mesh = owner->library->mesh(asset);
                return mesh ? &mesh->bounds : nullptr;
            }
            return session.catalog() ? session.catalog()->bounds(asset) : nullptr;
        };
        const auto result = owner->index.measure(session,resolve(session,id),descendants != 0,
                                                 axes,owner->assetRevision,lookup);
        const auto vector = [](glm::vec3 v) { return CosmicVector3{v.x,v.y,v.z}; };
        *output = {vector(result.box.lower),vector(result.box.upper),result.objects,result.meshes};
        owner->bounds.add(key,*output);
    });
}

int32_t cosmic_get_fields(CosmicRuntime* owner, uint64_t id, uint64_t script, CosmicField* output,
                          uint32_t capacity, uint32_t* written) {
    return accessScene(owner,[&](Session& session) {
        const auto& object = session.document().objects[resolve(session,id).slot];
        require(std::ranges::contains(object.scripts,script),"Script is not attached");
        const auto values = object.scriptFields.forScript(script);
        require(written && capacity >= values.size() && (output || values.empty()),"Missing script field storage");
        for (size_t i = 0; i < values.size(); ++i) output[i] = managed::writeField(values[i]);
        *written = uint32_t(values.size());
    });
}

int32_t cosmic_set_fields(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint64_t script,
                          const CosmicField* fields, uint32_t count) {
    const CosmicFieldEdit edit{id,script,fields,count,0};
    return cosmic_set_fields_batch(owner,stamp,&edit,1);
}

int32_t cosmic_set_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldEdit* edits,
                                uint32_t count) {
    return changeFields(owner,stamp,edits,count);
}

int32_t cosmic_patch_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldPatch* patches,
                                  uint32_t count) {
    return changeFields(owner,stamp,patches,count);
}

int32_t cosmic_save_new(CosmicRuntime* owner, CosmicStamp stamp, const char* path) {
    return command(owner,stamp,[&](Session& session) {
        require(!session.playing(),"Exit play before saving the authored scene");
        session.saveNew(session.revision(),pathOf(path));
    });
}

int32_t cosmic_create(CosmicRuntime* owner, CosmicStamp stamp, uint64_t parent, const char* name) {
    return command(owner,stamp,[&](Session& session) {
        require(name,"Missing object name");
        (void)session.create(session.revision(),{{0,parent},name});
    });
}

int32_t cosmic_rename(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const char* name) {
    return command(owner,stamp,[&](Session& session) {
        require(name,"Missing object name");
        session.rename(session.revision(),resolve(session,id),name);
    });
}

int32_t cosmic_create_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                            uint32_t count, uint64_t* firstId) {
    return command(owner,stamp,[&](Session& session) {
        require(firstId && items && count && count <= 1024,"Expected 1 to 1024 new objects");
        require(!session.playing(),"Cannot edit while playing");
        std::vector<Creation> batch;
        batch.reserve(count);
        size_t remaining = Session::defaultHistoryBudget;
        for (const auto& item : std::span(items,count)) {
            require(!item.reserved && item.nameBytes <= 1024 && (!item.nameBytes || item.name),"Invalid object name");
            require(item.scriptCount <= 64 && (!item.scriptCount || item.scripts),"Invalid script list");
            require(!item.reservedFields && item.fieldCount <= ScriptFields::maxPerObject &&
                    (!item.fieldCount || item.fields),"Invalid draft fields");
            auto parts = item.components;
            if (parts.flags & COSMIC_CREATE_IMPORTED_MESH) {
                require(owner->library && !(parts.flags & 4) && !parts.materials && !parts.materialCount,
                        "Imported defaults need a library and no explicit materials");
                const auto* mesh = owner->library->mesh(parts.mesh);
                require(mesh,"Unknown imported mesh");
                parts.flags = (parts.flags & ~uint32_t(COSMIC_CREATE_IMPORTED_MESH)) | 4u;
                parts.materialCount = uint32_t(mesh->materials.size());
                parts.materials = mesh->materials.data();
            }
            const auto references = (size_t(parts.materialCount)+item.scriptCount)*sizeof(AssetId)+
                                    item.fieldCount*sizeof(ScriptField);
            require(references <= remaining,"Creation exceeds undo memory budget");
            remaining -= references;
            auto& row = batch.emplace_back();
            if (item.parentIndex != UINT32_MAX) row.parentIndex = item.parentIndex;
            auto& object = row.object;
            object.transform = {0,item.parent,std::bit_cast<glm::mat4>(item.local)};
            if (item.nameBytes) object.name.assign(item.name,item.nameBytes);
            readComponents(object,parts);
            if (item.body) object.body=BodyComponent(*item.body);
            if (item.scriptCount) object.scripts.assign(item.scripts,item.scripts+item.scriptCount);
            if (item.fieldCount) {
                std::vector<ScriptField> fields;
                fields.reserve(item.fieldCount);
                for (const auto& field : std::span(item.fields,item.fieldCount)) {
                    if (field.kind == COSMIC_DRAFT_REFERENCE) {
                        require(field.value.integer >= 0,"Invalid draft target");
                        row.references.push_back({field.script,field.id,uint32_t(field.value.integer)});
                    } else {
                        if (field.kind == COSMIC_TEXT) {
                            require(field.value.text.size <= remaining,"Creation exceeds undo memory budget");
                            remaining -= field.value.text.size;
                        }
                        fields.push_back(managed::readField(field));
                    }
                }
                object.scriptFields = ScriptFields(std::move(fields));
            }
        }
        *firstId = session.createBatch(session.revision(),std::move(batch));
    });
}

int32_t cosmic_group(CosmicRuntime* owner, CosmicStamp stamp, const char* name, const uint64_t* members,
                     uint32_t count, const CosmicMatrix* pivot, const CosmicRigidBody* body, uint64_t* rootId) {
    return command(owner,stamp,[&](Session& session) {
        require(name && members && rootId && count && count<=1024,"Expected 1 to 1024 scene group members and a name");
        require(!session.playing(),"Cannot edit while playing");
        std::pmr::vector<Entity> targets{&owner->edits};
        targets.reserve(count);
        for (auto id : std::span(members,count)) targets.push_back(resolve(session,id));
        std::optional<glm::mat4> world;
        if (pivot) world=std::bit_cast<glm::mat4>(*pivot);
        *rootId=session.group(session.revision(),targets,name,world,body ? BodyComponent(*body) : BodyComponent{});
    });
}

const char* cosmic_body_root_issue(uint64_t parent, const CosmicMatrix* local) {
    if (!local) return "Missing body transform";
    return BodyComponent::rootIssue({0,parent,std::bit_cast<glm::mat4>(*local)});
}

int32_t cosmic_prefab_capture(CosmicRuntime* owner, CosmicStamp stamp, uint64_t root,
                              const uint8_t project[16], const uint8_t id[16], const char* name,
                              uint32_t nameBytes, CosmicPrefab** output) {
    if (output) *output=nullptr;
    return command(owner,stamp,[&](Session& session) {
        require(output && project && id && name && nameBytes && nameBytes<=Prefab::maxNameBytes,
                "Invalid prefab capture arguments");
        PrefabInfo info;
        std::memcpy(info.project.data(),project,16);
        std::memcpy(info.id.data(),id,16);
        info.name.assign(name,nameBytes);
        *output=new CosmicPrefab(session.capturePrefab(session.revision(),resolve(session,root),std::move(info)));
    });
}

int32_t cosmic_prefab_decode(const uint8_t* file, uint32_t bytes, CosmicPrefab** output) {
    if (output) *output=nullptr;
    return protect([&] {
        require(output && file && bytes && bytes<=Prefab::maxBytes,"Invalid prefab file");
        *output=new CosmicPrefab(Prefab::decode({reinterpret_cast<const char*>(file),bytes}));
    });
}

const CosmicPrefabInfo* cosmic_prefab_info(const CosmicPrefab* prefab) {
    return prefab ? &prefab->info : nullptr;
}

int32_t cosmic_prefab_encode(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                             const uint8_t** text, uint32_t* bytes) {
    if (encoding) *encoding=nullptr;
    if (text) *text=nullptr;
    if (bytes) *bytes=0;
    return protect([&] {
        require(prefab && encoding && text && bytes,"Missing prefab or encoding output");
        auto* result=new CosmicPrefabEncoding{prefab->value.encode()};
        *text=reinterpret_cast<const uint8_t*>(result->source.data());
        *bytes=uint32_t(result->source.size());
        *encoding=result;
    });
}

void cosmic_prefab_encoding_close(CosmicPrefabEncoding* encoding) { delete encoding; }
void cosmic_prefab_close(CosmicPrefab* prefab) { delete prefab; }

int32_t cosmic_instantiate(CosmicRuntime* owner, CosmicStamp stamp, const uint8_t project[16],
                            const CosmicPrefab* prefab, const CosmicPrefabPlacement* placements,
                            uint32_t count, const uint64_t* targets, uint32_t targetCount,
                            const CosmicScriptRule* rules, uint32_t ruleCount, CosmicInstances* result) {
    return command(owner,stamp,[&](Session& session) {
        require(!session.playing(),"Cannot edit while playing");
        require(result && prefab && placements && count &&
                uint64_t(count)*prefab->info.objects<=Document::maxObjects-session.world().size(),
                "Invalid prefab batch or insufficient scene capacity");
        require(project && !std::memcmp(project,prefab->info.project,16),"Prefab belongs to a different project");
        const auto width=prefab->info.inputCount;
        require((targets || !targetCount) && targetCount==uint64_t(count)*width &&
                targetCount<=Session::defaultHistoryBudget/sizeof(ScriptField),"Wrong number of prefab targets");
        std::pmr::vector<Entity> bindings{&owner->edits};
        bindings.reserve(targetCount);
        for (uint32_t i=0; i<targetCount; ++i) bindings.push_back(resolve(session,targets[i]));
        std::pmr::vector<PrefabPlacement> items{&owner->edits};
        items.reserve(count);
        for (uint32_t i=0; i<count; ++i) {
            const auto& p=placements[i];
            require(!(p.flags & ~uint32_t(COSMIC_PREFAB_LOCAL|COSMIC_PREFAB_NAME)) &&
                    (!p.nameBytes || (p.name && (p.flags & COSMIC_PREFAB_NAME))) && p.nameBytes<=1024,
                    "Invalid prefab placement");
            auto& item=items.emplace_back();
            if (p.parent) item.parent=resolve(session,p.parent);
            if (p.flags & COSMIC_PREFAB_LOCAL) item.local=std::bit_cast<glm::mat4>(p.local);
            if (p.flags & COSMIC_PREFAB_NAME) item.rootName=std::string_view(p.name?p.name:"",p.nameBytes);
            if (width) item.inputs=std::span(bindings).subspan(size_t(i)*width,width);
        }
        const auto schema=readRules(rules,ruleCount);
        const auto added=session.instantiate(session.revision(),prefab->value,items,schema);
        const auto& m=added.migration;
        *result={added.first,added.count,added.stride,{m.objects,m.fields,m.historyValues,m.states}};
    });
}

int32_t cosmic_duplicate(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id) {
    return command(owner,stamp,[&](Session& session) {
        session.duplicate(session.revision(),resolve(session,id));
    });
}

int32_t cosmic_components(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const CosmicComponents* parts) {
    return command(owner,stamp,[&](Session& session) {
        require(parts,"Missing components");
        const auto target = resolve(session,id);
        Object object{};
        readComponents(object,*parts);
        const auto& prior=session.document().objects[target.slot].light;
        if (object.light && prior) {
            object.light->innerRadians=prior->innerRadians;
            object.light->outerRadians=prior->outerRadians;
            object.light->moving=prior->moving;
        }
        session.setComponents(session.revision(),target,std::move(object.mesh),object.camera,object.light);
    });
}

int32_t cosmic_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                             CosmicLightProfile* output) {
    return command(owner,stamp,[&](Session& session) {
        const auto& lamp=session.document().objects[resolve(session,id).slot].light;
        require(output && lamp,"Expected a light and profile destination");
        *output={lamp->innerRadians,lamp->outerRadians,uint32_t(lamp->moving)};
    });
}

int32_t cosmic_set_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                 const CosmicLightProfile* profile, uint32_t create) {
    return command(owner,stamp,[&](Session& session) {
        require(profile && profile->moving<=1 && create<=1,"Invalid light profile");
        const auto target=resolve(session,id);
        const auto& object=session.document().objects[target.slot];
        require(create ? !object.light : bool(object.light),create ? "Object already has a light" : "Expected a light");
        auto lamp=object.light.value_or(scene::PointLight{{500,500,500},10,.08f});
        lamp.innerRadians=profile->innerRadians;
        lamp.outerRadians=profile->outerRadians;
        lamp.moving=profile->moving!=0;
        session.setComponents(session.revision(),target,object.mesh,object.camera,lamp);
    });
}

int32_t cosmic_scene_physics(CosmicRuntime* owner, CosmicStamp stamp, CosmicScenePhysics* output, uint32_t* present) {
    return command(owner,stamp,[&](Session& session) {
        require(output && present,"Missing physics settings destination");
        const auto& saved = session.document().physics;
        *output = saved ? saved->get() : physicsDefaults();
        *present = saved ? 1u : 0u;
    });
}

int32_t cosmic_set_scene_physics(CosmicRuntime* owner, CosmicStamp stamp, const CosmicScenePhysics* settings) {
    return command(owner,stamp,[&](Session& session) {
        std::optional<PhysicsSettings> next;
        if (settings) next.emplace(*settings);
        session.setPhysics(session.revision(),next);
    });
}

int32_t cosmic_scene_environment_v2(CosmicRuntime* owner, CosmicStamp stamp,
                                    CosmicSceneEnvironment* output, uint32_t* present, uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        require(output && present,"Missing scene lighting destination");
        require(bytes==sizeof(*output),"Mismatched scene lighting layout");
        const auto& saved=session.document().environment;
        *output=std::bit_cast<CosmicSceneEnvironment>(saved.value_or(EnvironmentSettings{}));
        *present=saved ? 1u : 0u;
    });
}

int32_t cosmic_set_scene_environment_v2(CosmicRuntime* owner, CosmicStamp stamp,
                                        const CosmicSceneEnvironment* settings, uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        require(bytes==sizeof(*settings),"Mismatched scene lighting layout");
        std::optional<EnvironmentSettings> next;
        if (settings) next=std::bit_cast<EnvironmentSettings>(*settings);
        session.setEnvironment(session.revision(),next);
    });
}

int32_t cosmic_set_bodies(CosmicRuntime* owner, CosmicStamp stamp, const CosmicBodyEdit* items, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        require(items && count && count<=1024,"Expected 1 to 1024 physics body edits");
        require(!session.playing(),"Cannot edit while playing");
        std::pmr::vector<BodyEdit> changes{&owner->edits};
        changes.reserve(count);
        for (const auto& entry : std::span(items,count)) {
            require(!entry.reserved && entry.present<=1,"Invalid physics component flags");
            changes.push_back({resolve(session,entry.object),entry.present ? BodyComponent(entry.settings) : BodyComponent{}});
        }
        session.setBodies(session.revision(),changes);
    });
}

int32_t cosmic_transforms(CosmicRuntime* owner, CosmicStamp stamp, const CosmicTransform* items, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        require(items && count && count <= session.world().size(),"Invalid transform count");
        static_assert(Document::maxObjects*sizeof(Transform)<=Session::defaultHistoryBudget);
        std::pmr::vector<Transform> poses{&owner->edits};
        poses.reserve(count);
        for (const auto& item : std::span(items,count))
            poses.push_back({item.id,item.parent,std::bit_cast<glm::mat4>(item.local)});
        session.transform(session.revision(),poses);
    });
}

int32_t cosmic_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const uint64_t* scripts, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        require(scripts || !count,"Missing script IDs");
        session.setScripts(session.revision(),resolve(session,id),{scripts,count});
    });
}

int32_t cosmic_select(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id) {
    return command(owner,stamp,[&](Session& session) {
        session.select(session.revision(),id ? resolve(session,id) : Entity{});
    });
}

int32_t cosmic_erase(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id) {
    return command(owner,stamp,[&](Session& session) { session.erase(session.revision(),resolve(session,id)); });
}

int32_t cosmic_undo(CosmicRuntime* owner, CosmicStamp stamp) {
    return command(owner,stamp,[](Session& session) { session.undo(session.revision()); });
}

int32_t cosmic_redo(CosmicRuntime* owner, CosmicStamp stamp) {
    return command(owner,stamp,[](Session& session) { session.redo(session.revision()); });
}

int32_t cosmic_play(CosmicRuntime* owner, CosmicStamp stamp, CosmicDispatch dispatch, void* context) {
    return cosmic_play_pooled(owner,stamp,dispatch,context,nullptr,0);
}

int32_t cosmic_play_pooled(CosmicRuntime* owner, CosmicStamp stamp, CosmicDispatch dispatch, void* context,
                           const CosmicPoolRule* rules, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        require(!session.playing(),"Scene is already playing");
        require(count<=Document::maxObjects && bool(rules)==bool(count),"Invalid play reserve rules");
        if (!owner->log) owner->log.emplace(256,&owner->storage);
        owner->index.releaseWorkers();
        auto play = std::make_unique<Play>(session,dispatch,context,owner->workerLimit,*owner->log,
                                           owner->profiler,std::span<const CosmicPoolRule>(rules,count));
        play->scripts.start();
        owner->play = std::move(play);
    });
}

int32_t cosmic_advance(CosmicRuntime* owner, CosmicStamp stamp, uint32_t ticks, CosmicInput input) {
    return cosmic_advance_actions(owner,stamp,ticks,input,0,0);
}

int32_t cosmic_advance_actions(CosmicRuntime* owner, CosmicStamp stamp, uint32_t ticks, CosmicInput input,
                                uint64_t held, uint64_t pulses) {
    return command(owner,stamp,[&](Session&) {
        require(owner->play && ticks && ticks <= 65'536,"Advance requires play and 1 to 65536 ticks");
        validateInput(input);
        try { owner->play->advance(ticks,input,{held,pulses}); }
        catch (...) { owner->abortPlay(); throw; }
    });
}

int32_t cosmic_advance_samples(CosmicRuntime* owner, CosmicStamp stamp, const CosmicTickInput* samples, uint32_t ticks) {
    return command(owner,stamp,[&](Session&) {
        require(owner->play && samples && ticks && ticks <= 65'536,"Advance requires play and 1 to 65536 samples");
        for (uint32_t i = 0; i < ticks; ++i) validateInput(samples[i].move);
        try {
            for (uint32_t i = 0; i < ticks; ++i) {
                const auto& sample = samples[i];
                owner->play->advance(1,sample.move,{sample.held,sample.pulses});
            }
        } catch (...) { owner->abortPlay(); throw; }
    });
}

int32_t cosmic_stop(CosmicRuntime* owner, CosmicStamp stamp) {
    return command(owner,stamp,[&](Session& session) {
        require(session.playing(),"No play session");
        owner->stop();
    });
}

} // extern "C"
