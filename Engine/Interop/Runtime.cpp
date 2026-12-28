#include "Runtime.h"
#ifdef COSMIC_STUDIO
#include "Viewport.hpp"
#include <Assets/Panorama.hpp>
#include <Renderer/FrameProgram.hpp>
#include "Playback.hpp"
#include "Gamepads.hpp"
#include <Renderer/Lighting.hpp>
#include <Content/Images.h>
#include <Content/ExpressionColor.h>
#include <Content/Revision.hpp>
#endif
#ifdef COSMIC_PLAYER
#include "PlayerScene.hpp"
#include "PlayerStream.hpp"
#endif
#include "Play.hpp"
#include <Scene/MotionPlan.hpp>
#include "FieldBridge.h"
#include "CollisionSource.hpp"
#include "PoolRule.hpp"
#include "PrefabBridge.h"
#include <Content/Character.hpp>
#include <Content/CharacterFrame.hpp>
#include <Content/LevelAssets.hpp>
#include <Core/Paths.hpp>
#include <Core/LightBudget.hpp>
#include <Core/ScratchArena.hpp>
#include <Core/Telemetry.hpp>
#include <Platform/PublishFile.hpp>
#include <Scene/SceneFile.hpp>
#include <Scene/Placement.h>
#include <Scene/VisualBoundsIndex.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <map>
#include <unordered_map>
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
static_assert(sizeof(CosmicBodyEdit)==104 && offsetof(CosmicBodyEdit,settings)==16);
static_assert(sizeof(CosmicSceneEnvironment)==264 && sizeof(EnvironmentSettings)==sizeof(CosmicSceneEnvironment) &&
              offsetof(EnvironmentSettings,shadowDistance)==220 &&
              offsetof(EnvironmentSettings,panorama)==offsetof(CosmicSceneEnvironment,panorama) &&
              offsetof(EnvironmentSettings,residentTextureSide)==offsetof(CosmicSceneEnvironment,residentTextureSide) &&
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

bool lightingBytes(uint32_t bytes) noexcept {
    return bytes==sizeof(CosmicSceneEnvironment) || bytes==offsetof(CosmicSceneEnvironment,shadowDistance);
}

EnvironmentSettings readLighting(const CosmicSceneEnvironment* value,uint32_t bytes,EnvironmentSettings base={}) {
    require(lightingBytes(bytes),"Mismatched scene lighting layout");
    static_assert(std::is_trivially_copyable_v<EnvironmentSettings>);
    std::memcpy(&base,value,bytes);
    return base;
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

CosmicLightProfile lightProfile(const scene::PointLight& lamp) {
    return {float(lamp.innerRadians),float(lamp.outerRadians),
            (lamp.moving ? COSMIC_LIGHT_MOVING : 0u)|(lamp.directional ? COSMIC_LIGHT_DIRECTIONAL : 0u)|
            (uint32_t(lamp.emission.shape)<<2)|(uint32_t(lamp.emission.decay)<<4)|
            (lamp.emission.shadows ? 0u : COSMIC_LIGHT_NO_SHADOWS)|
            (lamp.emission.enabled ? 0u : COSMIC_LIGHT_DISABLED)|
            (lamp.emission.cone ? COSMIC_LIGHT_CONE : 0u)};
}

void applyProfile(scene::PointLight& lamp, const CosmicLightProfile& profile) {
    require(profile.flags<=511u,"Invalid light profile flags");
    lamp.emission={LightShape((profile.flags&COSMIC_LIGHT_SHAPE_MASK)>>2),
                   LightDecay((profile.flags&COSMIC_LIGHT_DECAY_MASK)>>4),
                   !(profile.flags&COSMIC_LIGHT_NO_SHADOWS),!(profile.flags&COSMIC_LIGHT_DISABLED),
                   (profile.flags&COSMIC_LIGHT_CONE)!=0,lamp.emission.falloff,lamp.emission.controls};
    // The existing profile ABI uses binary32. Preserve untouched authored
    // edges through inspector or script edits, including sub-ULP falloffs.
    if (profile.innerRadians!=float(lamp.innerRadians)) lamp.innerRadians=profile.innerRadians;
    if (profile.outerRadians!=float(lamp.outerRadians)) lamp.outerRadians=profile.outerRadians;
    lamp.moving=(profile.flags&COSMIC_LIGHT_MOVING)!=0;
    lamp.directional=(profile.flags&COSMIC_LIGHT_DIRECTIONAL)!=0;
}

CosmicCameraProfile cameraProfile(const Camera& camera) {
    const auto& p=camera.projection;
    return {p.nearClip,p.farClip,p.orthographicHeight,p.aspectRatio,camera.viewport.x,camera.viewport.y,
            camera.viewport.z,camera.viewport.w,uint32_t(camera.output),camera.priority};
}

Camera readCamera(float fov,const CosmicCameraProfile& profile) {
    Camera camera{fov,{profile.nearClip,profile.farClip,profile.orthographicHeight,profile.aspectRatio},
                  CameraOutput(profile.output),profile.priority,{profile.x,profile.y,profile.width,profile.height}};
    camera.validate();
    return camera;
}

void readComponents(Object& object, const CosmicComponents& parts, const CosmicLightProfile* profile,
                    const CosmicCameraProfile* lens=nullptr, const Object* existing=nullptr,
                    const scene::PointLight* priorLamp=nullptr) {
    require(!(parts.flags & ~7u),"Invalid component flags");
    if (parts.flags & 4) {
        require(parts.materials && parts.materialCount && parts.materialCount <= 65'536,"Invalid material count");
        object.mesh.emplace();
        object.mesh->asset = parts.mesh;
        if (existing && existing->mesh && existing->mesh->asset==parts.mesh) {
            object.mesh->motion=existing->mesh->motion;
            object.mesh->attributes=existing->mesh->attributes;
        }
        object.mesh->materials.assign(parts.materials,parts.materials+parts.materialCount);
    } else {
        require(!parts.mesh && !parts.materialCount,"Unexpected mesh data");
    }
    if (parts.flags & 1) {
        if (lens) object.camera=readCamera(parts.fov,*lens);
        else {
            if (existing) object.camera=existing->camera;
            if (!object.camera) object.camera.emplace();
            object.camera->verticalFovRadians=parts.fov;
        }
    }
    if (parts.flags & 2) {
        object.light = scene::PointLight{{parts.red,parts.green,parts.blue},parts.range,parts.radius};
        // The fixed-size profile contains flags and cone angles. An edit
        // through it must preserve the remaining authored parameters.
        if (existing && existing->light) priorLamp=&*existing->light;
        if (priorLamp) {
            object.light->emission=priorLamp->emission;
            object.light->projectionMaterial=priorLamp->projectionMaterial;
            object.light->innerRadians=priorLamp->innerRadians;
            object.light->outerRadians=priorLamp->outerRadians;
        }
        if (profile) applyProfile(*object.light,*profile);
    } else if (profile) {
        require(profile->innerRadians==0 && profile->outerRadians==0 && !profile->flags,
                "A light profile requires a lamp");
    }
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
    std::filesystem::path motionFile;
    uint64_t motionLimit{content::Loader::defaultMotionLimit};
    std::shared_ptr<const content::CharacterMotion> indexedMotion;
    const content::CharacterMotion* motion() const noexcept {
        return indexedMotion ? indexedMotion.get() : character.get();
    }
    uint32_t characterSlots{};
    std::unique_ptr<animation::Pose> scriptPose;
    // The accepted revision is immutable. Materialize rest bounds only for editing
    // and finish before dispatching any parallel hierarchy queries.
    std::optional<Bounds> characterRest;
    struct PartSample { Bounds bounds; glm::mat4 node; };
    using PoseBounds=std::map<AssetId,PartSample>;
    // Complete the immutable table on the session thread. Worker tasks
    // must not insert into it or evaluate the same rig for every copy.
    static PoseBounds sampleBounds(const content::Character& actor,animation::Time time={}) {
        animation::Pose pose(actor.rig());
        if (time.clip!=animation::none || time.seconds!=0) pose.sample(time);
        PoseBounds result;
        for (const auto& part:actor.parts()) {
            const auto* mesh=actor.library()->mesh(part.mesh);
            require(mesh,"Missing animated part geometry");
            result.emplace(part.mesh,PartSample{
                actor.partBounds(*mesh,part,pose.palette(),{},pose.weights(),pose.jointBases(),pose.jointOrigins()),
                pose.models()[part.rigNode]});
        }
        return result;
    }
    PoseBounds meshRest;
    const PoseBounds& restPose() {
        if (character && !character->parts().empty() && meshRest.empty()) meshRest=sampleBounds(*character);
        return meshRest;
    }
    struct VisualLookup {
        const PoseBounds& sampled;
        const content::Library* library;
        const scene::AssetCatalog* catalog;
        const Bounds* operator()(AssetId asset) const {
            if (const auto it=sampled.find(asset);it!=sampled.end()) return &it->second.bounds;
            if (library) {
                const auto* mesh=library->mesh(asset);
                return mesh ? &mesh->bounds : nullptr;
            }
            return catalog ? catalog->bounds(asset) : nullptr;
        }
        const glm::mat4& nodeTransform(AssetId asset) const {
            const auto it=sampled.find(asset);
            require(it!=sampled.end(),"Missing animated instance node");
            return it->second.node;
        }
    };
    const Bounds& restBounds(AssetId asset=0) {
        if (asset) return restPose().at(asset).bounds;
        if (!characterRest) characterRest=character->bounds();
        return *characterRest;
    }
#ifdef COSMIC_PLAYER
    std::unique_ptr<managed::PlayerStream> stream;
    scene::MotionPlan movement;
#endif
    uint64_t assetRevision{};
    // Frozen images also follow temporary artwork in Play. Keep that
    // generation separate from the revision exposed to project tools.
    uint64_t displayRevision{};
    void installedAssets() noexcept {
        ++assetRevision;
        ++displayRevision;
    }
    // A Play preview is scoped to the current run. Scripts, source
    // inspection, save identity and edit history keep the original assets.
    content::LibraryPtr previewLibrary;
    content::CharacterPtr previewCharacter;
    RecentBounds bounds;
    VisualBoundsIndex index{&storage,workerLimit};
    CosmicRuntime(const std::filesystem::path& path, const char* catalog, uint32_t limit, bool imported = false,
                  const char* cache = nullptr,uint64_t sourceMotionLimit=0,bool readOnlyCache=false)
        : session(Session::load(path)), workerLimit(limit),
          catalogPath(catalog ? std::filesystem::absolute(pathOf(catalog)) : std::filesystem::path{}) {
        if (imported) {
            if (sourceMotionLimit) {
                character=content::Character::openEditable(catalogPath,sourceMotionLimit,std::min(8u,limit));
                library=character->library();
            } else {
                content::Loader loader(std::min(8u,limit));
                if (!cache) library=loader.open(catalogPath);
                else if (readOnlyCache) library=loader.openCachedReadOnly(catalogPath,pathOf(cache));
                else library=loader.openCached(catalogPath,pathOf(cache));
                character=content::Character::fromLibrary(library);
            }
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
        if (previewLibrary) ++displayRevision;
        previewCharacter.reset();
        previewLibrary.reset();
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
uint32_t playerWorkers(const CosmicRuntime& owner) noexcept { return owner.workerLimit; }
std::span<const scene::AssetId> playerMovement(const CosmicRuntime& owner) noexcept { return owner.movement; }
TickProfiler& playerProfiler(CosmicRuntime& owner) noexcept { return owner.profiler; }
const DiagnosticLog* playerJournal(const CosmicRuntime& owner) noexcept {
    return owner.log ? &*owner.log : nullptr;
}
std::shared_ptr<trace::Recorder> playerRecorder(CosmicRuntime& owner) noexcept { return owner.telemetry; }
} // namespace cosmic::managed

extern "C" __declspec(dllexport) int32_t cosmic_player_open_cached_library(
    const char* path,const char* library,const char* cache,uint32_t workers,CosmicRuntime** output) {
    if (output) *output=nullptr;
    return protect([&] {
        require(output && library && *library && cache && *cache && workers && workers<=64,
                "Expected a source library, private cache directory and valid worker limit");
        *output=new CosmicRuntime(pathOf(path),library,workers,true,cache,0,true);
    });
}

extern "C" __declspec(dllexport) int32_t cosmic_player_motion_slots(
    CosmicRuntime* owner,const uint64_t* assets,uint32_t count) noexcept {
    return protect([&] {
        require(owner && !owner->play && owner->movement.empty() && assets && count &&
                count<=Document::maxObjects,"Invalid player mesh motion setup");
        const std::span plan(assets,count);
        require(plan.front() && std::ranges::is_sorted(plan),"Expected sorted mesh motion reservations");
        owner->movement.assign(plan.begin(),plan.end());
    });
}

static int32_t openIndexedPlayer(
    const char* path, const char* file, const char* index, uint64_t payload, uint64_t upload, uint64_t gpu,
    uint64_t preload, uint32_t workerLimit, uint32_t resumeOrdinal, CosmicRuntime** output, bool capture,
    const uint8_t* routes=nullptr, uint32_t length=0,const char* motion=nullptr,uint64_t motionLimit=0,
    uint32_t slots=0) noexcept {
    if (output) *output=nullptr;
    return protect([&] {
        require(output && workerLimit && workerLimit<=64 && payload && upload && gpu,"Invalid player stream limits");
        auto owner=std::make_unique<CosmicRuntime>(pathOf(path),nullptr,workerLimit);
        trace::Binding bound(*owner->telemetry);
        if (capture) owner->telemetry->configure(0,true);
        trace::Span open(trace::Kind::AssetOpen);
        auto pack=content::StreamPack::open(pathOf(file),pathOf(index),payload);
        require(!length || (routes && length==pack.levelCount()*pack.levelCount()),"Incorrect indexed level route count");
        if (motion) {
            require(motionLimit && slots<=4096 && (slots || pack.levelCount()<=1),"Invalid indexed animation limits");
            owner->indexedMotion=content::CharacterMotion::openIndexed(pack,pathOf(motion),motionLimit);
            owner->characterSlots=slots;
        }
        owner->stream=std::make_unique<managed::PlayerStream>(owner->session,std::move(pack),upload,gpu,
            preload,std::min(workerLimit,8u),resumeOrdinal,std::span<const uint8_t>(routes,length),
            owner->indexedMotion,owner->characterSlots);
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

extern "C" __declspec(dllexport) int32_t cosmic_player_open_routed_level(
    const char* path, const char* file, const char* index, uint64_t payload, uint64_t upload, uint64_t gpu,
    uint64_t preload, uint32_t workerLimit, uint32_t resumeOrdinal, uint32_t capture,
    const uint8_t* routes, uint32_t length, CosmicRuntime** output) noexcept {
    return openIndexedPlayer(path,file,index,payload,upload,gpu,preload,workerLimit,resumeOrdinal,output,capture!=0,
                             routes,length);
}
extern "C" __declspec(dllexport) int32_t cosmic_player_open_indexed_character(
    const char* path,const char* file,const char* index,uint64_t payload,uint64_t upload,uint64_t gpu,
    uint64_t preload,uint32_t workerLimit,uint32_t resumeOrdinal,uint32_t capture,
    const uint8_t* routes,uint32_t length,const char* motion,uint64_t motionLimit,uint32_t slots,
    CosmicRuntime** output) noexcept {
    return openIndexedPlayer(path,file,index,payload,upload,gpu,preload,workerLimit,resumeOrdinal,output,capture!=0,
        routes,length,motion,motionLimit,slots);
}
#endif

struct CosmicLoad {
    std::filesystem::path path;
    unsigned workers{};
    CosmicStamp stamp{};
    content::LibraryPtr previous, candidate;
    content::CharacterPtr previousCharacter, candidateCharacter;
    std::filesystem::path motionFile;
    uint64_t motionLimit{};
    std::shared_ptr<const AssetCatalog> prior;
    std::optional<CatalogChange> change;
    std::stop_source cancellation;
    std::string recipe;
    std::filesystem::path stagedMount;
    bool started{}, consumed{}, verified{}, preview{};

    CosmicLoad(const CosmicRuntime& owner, CosmicStamp expected)
        : path(owner.catalogPath), workers(std::min(8u,owner.workerLimit)), stamp(expected),
          previous(owner.library), previousCharacter(owner.character), motionFile(owner.motionFile),
          motionLimit(owner.motionLimit), prior(owner.session.shareCatalog()), preview(bool(owner.play)) {}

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
        if (previousCharacter) {
            require(candidateCharacter && candidateCharacter->library()==next,
                    "Expected the matching character and library");
            const auto priorParts=previousCharacter->parts(),parts=candidateCharacter->parts();
            const auto priorTracks=previousCharacter->nodeTracks(),tracks=candidateCharacter->nodeTracks();
            require(priorTracks.size()==tracks.size() || (!stagedMount.empty() && priorTracks.size()<tracks.size()),
                    "Character replacement changed the transform controller count");
            for (size_t i=0;i<priorTracks.size();++i)
                require(priorTracks[i].id==tracks[i].id && priorTracks[i].node==tracks[i].node,
                        "Character replacement changed a transform controller binding");
            // An append owns a new mesh ID range. Every old binding is a
            // prefix of the result, including across several actor drops.
            require(priorParts.size()==parts.size() || (!stagedMount.empty() && priorParts.size()<parts.size()),
                    "Character replacement changed the animated mesh count");
            for (size_t i=0;i<priorParts.size();++i)
                require(priorParts[i].mesh==parts[i].mesh && priorParts[i].parent==parts[i].parent,
                        "Character replacement changed the animated mesh or parent IDs");
        }
        if (preview) {
            require(bool(previousCharacter)==bool(candidateCharacter),
                    "Stop Play to change the animation layout");
            require(recipe.empty() && previous->sameLayout(*next),
                    "Live artwork requires matching mesh and material IDs, names and slots. Stop Play to change the library layout.");
            if (previousCharacter) previousCharacter->requirePlaybackLayout(*candidateCharacter);
        }
        change.emplace(prior,next->catalog());
        require(recipe.empty() || change->preservesBindings(),"Model addition changed existing assets");
        require(!cancellation.stop_requested(),"Cancelled library request");
        candidate = std::move(next);
    }

    content::LibraryPtr rebuild() {
        const auto token=cancellation.get_token();
        content::LibraryPtr library;
#ifdef COSMIC_STUDIO
        if (!recipe.empty())
            library=content::prepareRevision(path,recipe,previous,workers,token,motionLimit);
        else
#endif
            library=content::Loader(workers,motionLimit).open(path,previous,token);
        candidateCharacter=motionFile.empty() ? content::Character::fromLibrary(library) :
            content::Character::openMotion(library,motionFile,motionLimit,token);
        return library;
    }

    void prepare() {
        start();
        ready(rebuild());
    }

    void prepareModel(const CosmicModelRequest& request, CosmicModelPreview& info, CosmicPrefab*& output) {
        require(!preview,"Stop Play before adding a new model");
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
        auto staged = content::Loader(workers,motionLimit).stageSource(path,previous,file,stage,selection,cancellation.get_token());
        recipe = std::move(staged.recipe);
        stagedMount = stage;
        const auto meshes = previous->meshes().size(), layers = previous->materials().size();
        const auto& next = *staged.library;
        // Projectors can add an image material without adding any geometry.
        const bool hasMeshes=next.meshes().size()>meshes,hasMaterials=next.materials().size()>layers;
        require(next.meshes().size()>=meshes && next.materials().size()>=layers && (!hasMeshes || hasMaterials) &&
                next.files().size()>previous->files().size() && next.warnings().size()>=previous->warnings().size() &&
                next.models().size()==previous->models().size()+1 && !recipe.empty(),"Incomplete model import");
        const auto light=next.models().back().imageLight;
        auto assembly=std::make_unique<CosmicPrefab>(Prefab::fromModel(std::move(identity),std::move(staged.scene),light));
        assembly->modelLight=light;
        candidateCharacter=previousCharacter ? previousCharacter->withAddition(staged.library) :
                                               content::Character::fromLibrary(staged.library);
        ready(std::move(staged.library));
        info = {reinterpret_cast<const uint8_t*>(recipe.data()),next.digest().bytes.data(),
                hasMeshes ? next.meshes()[meshes].id : 0,hasMaterials ? next.materials()[layers].id : 0,
                uint32_t(recipe.size()),
                uint32_t(next.meshes().size()-meshes),uint32_t(next.materials().size()-layers),
                uint32_t(next.files().size()-previous->files().size()),
                uint32_t(next.warnings().size()-previous->warnings().size()),0};
        output = assembly.release();
    }

    void commit(CosmicRuntime& owner, const std::function<void()>& publish = {}) {
        const auto now = owner.stamp();
        if (preview) {
            // Tick advance is fine. Never install a result from another world.
            require(owner.play && !publish && !consumed && candidate && owner.library==previous &&
                    now.generation==stamp.generation && !cancellation.stop_requested(),
                    "Obsolete play preview. Reload artwork again in the current level.");
            consumed=true;
            owner.previewLibrary=candidate;
            owner.previewCharacter=candidateCharacter;
            ++owner.displayRevision;
            return;
        }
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
        if (candidateCharacter) {
            owner.character=candidateCharacter;
            owner.scriptPose.reset();
            owner.characterRest.reset();
            owner.meshRest.clear();
        }
        owner.installedAssets();
    }
};

struct CosmicSceneLoad { SceneLoad plan; };
struct CosmicComposition {
    Document document;
    std::vector<std::pair<uint64_t,uint64_t>> ranges;
    std::string encoded;
    uint32_t inputBytes{};
};
struct CosmicLevel {
    managed::PreparedPlay plan;
    std::shared_ptr<trace::Recorder> telemetry;
    trace::Ids ids;
    std::optional<uint32_t> characterSlots{};
    std::shared_ptr<const content::CharacterMotion> motion{};
#ifdef COSMIC_PLAYER
    std::optional<managed::PlayerStream::Request> request{};
#endif
};
// The immutable provider is retained by reference. Replacing the catalog
// or unloading a project cannot change a completed copy in another thread.
struct SnapshotAssets {
    content::LibraryPtr library;
    content::CharacterPtr character;
    uint32_t characterSlots{};
    std::shared_ptr<const AssetCatalog> catalog;
    explicit SnapshotAssets(const CosmicRuntime& owner,bool display=false) : library(owner.library),character(owner.character) {
        if (display && owner.play && owner.previewLibrary) {
            library=owner.previewLibrary;
            character=owner.previewCharacter;
        }
        if (character) characterSlots=owner.characterSlots;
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
    std::vector<uint64_t> scripts;
    std::vector<CosmicPoolRule> pools;
    uint32_t requiredSlots{},controllers{},peakLevel{},levels{};
    bool knownScripts{};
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
        : document(owner.current().snapshot()), resources(owner,true), assetRevision(owner.displayRevision) {}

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
        require(edits && count && count<=Document::maxObjects,"Expected a nonempty component batch within the document limit");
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
        (object.mesh ? 4u : 0u) | (object.scripts.empty() ? 0u : 8u) | (object.body ? 16u : 0u) |
        (object.mount && object.mount->controller() ? 32u : 0u);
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

namespace {
// Count clones before publication. Pool templates are disjoint roots.
// Memoizing the root capacity also handles arbitrarily deep descendants.
struct CharacterCount {
    uint32_t slots{},controllers{};
};
static CharacterCount characterReservation(const Document& scene,const content::CharacterMotion& motion,
        std::span<const uint64_t> scripts,managed::PlannedPools& pools,uint32_t capacity,bool playback=true) {
    std::vector<content::Character::Controller> owners;
    std::vector<content::Character::Placement> placements;
    const bool automatic=playback && !capacity && !scripts.empty();
    const auto minimum=content::Character::requiredSlots(scene,scripts,capacity,&owners,motion.parts(),
        automatic ? &placements : nullptr,0,nullptr,motion.nodeTracks());
    CharacterCount result{minimum,uint32_t(owners.size())};
    for (const auto& owner:owners) {
        const auto copies=pools.reserved(owner.object);
        if (!copies) continue;
        result.slots+=copies-1;
        result.controllers+=copies-1;
        if (result.slots>4096 || (capacity && result.slots>capacity))
            throw std::length_error("Not enough reserved character slots for pooled branches in this scene");
    }
    // A script can detach any number of inherited parts or transform
    // tracks from their controller. They all fit in one shared rest pose.
    // A scene that already has an unowned placement has that pose today.
    if (automatic && placements.size()>owners.size() && result.slots==result.controllers && result.slots<4096)
        ++result.slots;
    return result;
}

static CharacterCount characterReservation(const Document& scene,const content::CharacterMotion& motion,
        std::span<const uint64_t> scripts,std::span<const CosmicPoolRule> rules,uint32_t capacity,bool playback=true) {
    managed::PlannedPools pools(scene,rules);
    return characterReservation(scene,motion,scripts,pools,capacity,playback);
}

static void checkLightBudget(const Document& scene,const content::Library& library,
                             managed::PlannedPools& pools,std::stop_token cancel) {
    LightBudget budget;
    for (const auto& item:scene.objects) {
        if (!item.light) continue;
        if (item.light->projectionMaterial && !library.material(item.light->projectionMaterial))
            throw std::invalid_argument("Unknown light projection material "+std::to_string(item.light->projectionMaterial));
        if (const auto count=pools.reserved(item.transform.id)) budget.reserved+=count;
        else ++budget.active;
        budget.observe(item.transform.id);
    }
    std::vector<AssetId> emitting;
    for (const auto& item:scene.objects) {
        require(!cancel.stop_requested(),"Level measurement cancelled");
        if (!item.mesh) continue;
        emitting.clear();
        for (auto id:item.mesh->materials) {
            const auto* material=library.material(id);
            if (!material) throw std::invalid_argument("Unknown material "+std::to_string(id));
            const auto& pixels=*material->data;
            if (!pixels.decal && !pixels.blend && pixels.profile.model==content::SurfaceModel::Emitter)
                emitting.push_back(id);
        }
        if (emitting.empty()) continue;
        std::ranges::sort(emitting);
        const auto groups=std::unique(emitting.begin(),emitting.end())-emitting.begin();
        const auto count=pools.reserved(item.transform.id);
        budget.emitters+=uint64_t(groups)*std::max(1u,count);
        if (count) budget.hiddenEmitters+=uint64_t(groups)*count;
        budget.observe(item.transform.id);
    }
    budget.validate();
}

static_assert(sizeof(CosmicParticleState)==144 && offsetof(CosmicParticleState,age)==128 &&
              offsetof(CosmicParticleState,color)==84);

static CosmicParticleState readParticles(const Session& session,Entity entity) {
    const auto& component=session.document().objects[entity.slot].particles;
    if (!component) return {};
    const auto state=component->at(session.fixedTick(),session.activationTick(entity.slot));
    const auto& e=state.emitter;
    return {e.seed,e.rate,e.burst,e.lifetime,e.duration,e.delay,e.warmup,uint32_t(e.additive),
            {e.extent.x,e.extent.y,e.extent.z},{e.velocity.x,e.velocity.y,e.velocity.z},
            {e.acceleration.x,e.acceleration.y,e.acceleration.z},e.spread,e.drag,e.radius,e.endRadius,
            {e.color.x,e.color.y,e.color.z,e.color.w},{e.endColor.x,e.endColor.y,e.endColor.z,e.endColor.w},
            e.edge,e.fade,e.stretch,state.age,uint32_t(state.playback),1};
}

static ParticleComponent particleComponent(const CosmicParticleState& s,uint64_t origin) {
    require(s.present<=1 && s.additive<=1,"Invalid particle flags");
    if (!s.present) return {};
    ParticleEmitter e{s.seed,s.rate,s.burst,s.lifetime,s.duration,s.delay,s.warmup,bool(s.additive),
                      {s.extent[0],s.extent[1],s.extent[2]},{s.velocity[0],s.velocity[1],s.velocity[2]},
                      {s.acceleration[0],s.acceleration[1],s.acceleration[2]},s.spread,s.drag,s.radius,s.endRadius,
                      {s.color[0],s.color[1],s.color[2],s.color[3]},
                      {s.endColor[0],s.endColor[1],s.endColor[2],s.endColor[3]},s.edge,s.fade,s.stretch};
    return ParticleComponent({e,ParticlePlayback(s.playback),s.age,origin});
}
} // namespace

extern "C" {

uint32_t cosmic_version() { return COSMIC_SCRIPT_VERSION; }
uint32_t cosmic_script_options() { return uint32_t(COSMIC_IDLE_FIXED) | uint32_t(COSMIC_GAMEPLAY_COMMANDS); }
const char* cosmic_error() { return failure; }

#ifdef COSMIC_STUDIO
static_assert(sizeof(CosmicViewRequest)==64 && sizeof(CosmicViewFrame)==80);
static_assert(sizeof(CosmicViewRequestV2)==80 && sizeof(CosmicViewFrameV2)==96);

int32_t cosmic_studio_branches(CosmicRuntime* owner, CosmicStamp stamp, const uint64_t* roots,
                             uint32_t count, uint32_t copy, uint64_t* results) {
    return command(owner,stamp,[&](Session& session) {
        require(roots && count && count<=session.world().size() && copy<=1 && (!copy || results),"Invalid branch selection");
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
        require(sample.mix>=0 && sample.mix<=1,"Invalid fade or wrap");
        const auto cursor=[&](uint32_t clip,uint64_t tick,bool loop) {
            return rig.atTick(clip,tick,120,loop ? animation::Wrap::Loop : animation::Wrap::Clamp);
        };
        if (!source->skeleton) source->skeleton=std::make_unique<animation::Pose>(rig);
        auto& solver=*source->skeleton;
        solver.sample(cursor(sample.firstClip,sample.firstTick,(sample.flags&content::CharacterFrame::firstLoop)!=0),
                      cursor(sample.secondClip,sample.secondTick,(sample.flags&content::CharacterFrame::secondLoop)!=0),sample.mix,sample.layers(rig));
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
    uint32_t actual{};
    return cosmic_studio_preview(source,nullptr,mesh,material,side,yaw,pitch,bgra,count,&actual);
}

int32_t cosmic_studio_model_thumbnail(const CosmicViewSource* source,const CosmicPrefab* model,
        uint32_t side,float yaw,float pitch,uint32_t* bgra,uint32_t count) {
    uint32_t actual{};
    return cosmic_studio_preview(source,model,0,0,side,yaw,pitch,bgra,count,&actual);
}

int32_t cosmic_studio_preview(const CosmicViewSource* source,const CosmicPrefab* model,
        uint64_t mesh,uint64_t material,uint32_t side,float yaw,float pitch,uint32_t* bgra,
        uint32_t count,uint32_t* rasterSide) {
    return protect([&] {
        require(source && bgra && rasterSide && bool(model)!=bool(mesh || material) &&
                side>=32 && side<=512 && count==side*side &&
                std::isfinite(yaw) && std::isfinite(pitch),"Invalid thumbnail request");
        *rasterSide=model ? source->modelThumbnail(model->value,side,yaw,pitch,{bgra,count})
                          : source->thumbnail(mesh,material,side,yaw,pitch,{bgra,count});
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
                color && surface && textureSide>=4 && textureSide<=content::ImportOptions::maximumTextureSize && bytes==textureSide*textureSide*4,
                "Invalid graph preview request");
        source->thumbnail(mesh,0,side,yaw,pitch,{bgra,count},{color,bytes},{surface,bytes},textureSide,cutoff,profile);
    });
}

int32_t cosmic_studio_surface_specular(const CosmicViewSource* source,uint64_t mesh,uint32_t side,
        float yaw,float pitch,uint32_t* bgra,uint32_t count,const uint8_t* color,const uint8_t* surface,
        uint32_t bytes,uint32_t textureSide,float cutoff,const CosmicSurfaceProfile* data,uint32_t profileBytes,
        const uint8_t* reflectance,const CosmicMaterialChannels* channels,uint32_t channelBytes) {
    return protect([&] {
        static_assert(sizeof(CosmicMaterialPreview)==sizeof(CosmicMaterialChannels)+sizeof(uint32_t));
        // Accept both earlier prefixes without reading an added tail
        // beyond a previous caller's allocation.
        CosmicOpacityPreview parameters{};
        const auto* opacity=channelBytes==sizeof(parameters) || channelBytes==offsetof(CosmicOpacityPreview,linear) ||
            channelBytes==offsetof(CosmicOpacityPreview,independent) ? &parameters : nullptr;
        const bool extended=opacity || channelBytes==sizeof(CosmicMaterialPreview);
        require(data && profileBytes==sizeof(*data) && channels && (extended || channelBytes==sizeof(*channels)),
                "Missing specular preview parameters");
        if (opacity) std::memcpy(&parameters,channels,channelBytes);
        const auto profile=std::bit_cast<content::SurfaceProfile>(*data);
        const auto frontOnly=extended ? reinterpret_cast<const CosmicMaterialPreview*>(channels)->frontOnly : 0u;
        require(frontOnly<=1 && (!frontOnly || profile.model==content::SurfaceModel::Solid),
                "Invalid face culling for a solid preview");
        MaterialSampling sampling;
        sampling.color.bits=channels->colorSampler;
        sampling.surface.bits=channels->surfaceSampler;
        sampling.normal.bits=channels->normalSampler;
        sampling.emission.bits=channels->emissionSampler;
        sampling.occlusion.bits=channels->occlusionSampler;
        require(source && bgra && side>=32 && side<=512 && count==side*side &&
                std::isfinite(yaw) && std::isfinite(pitch) && sampling.valid() && channels->blend<=1 &&
                profile.valid(cutoff,false,channels->blend!=0) && (!reflectance || !profile.unlit()) &&
                color && surface && textureSide>=4 && textureSide<=content::ImportOptions::maximumTextureSize &&
                bytes==textureSide*textureSide*4,"Invalid specular preview request");
        source->thumbnail(mesh,0,side,yaw,pitch,{bgra,count},{color,bytes},{surface,bytes},textureSide,
                          cutoff,profile,{reflectance,reflectance ? bytes : 0u},sampling,frontOnly!=0,channels->blend!=0,opacity);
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

int32_t cosmic_studio_material_channels(const CosmicViewSource* source,uint64_t id,
        CosmicMaterialChannels* out,uint32_t size,uint8_t* lighting,uint32_t bytes) {
    return protect([&] {
        require(source && source->library && out && size==sizeof(*out),"Invalid graph channel request");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        const auto& pixels=*material->data;
        const auto& sampling=pixels.sampling;
        *out={uint32_t(pixels.blend),uint32_t(!pixels.lighting.empty()),
              pixels.emission.x,pixels.emission.y,pixels.emission.z,
              sampling.color.bits,sampling.surface.bits,sampling.normal.bits,
              sampling.emission.bits,sampling.occlusion.bits};
        if (lighting || bytes) {
            require(lighting && bytes && pixels.lighting.size()==bytes,"Material lighting dimensions changed");
            std::ranges::copy(pixels.lighting,lighting);
        }
    });
}

int32_t cosmic_studio_material_reflectance(const CosmicViewSource* source,uint64_t id,
        uint32_t* present,uint8_t* reflectance,uint32_t bytes) {
    return protect([&] {
        require(source && source->library && present,"Invalid material reflectance request");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        const auto& image=material->data->reflectance;
        if (reflectance || bytes) {
            require(reflectance && bytes && image.size()==bytes,"Material reflectance dimensions changed");
            std::ranges::copy(image,reflectance);
        }
        *present=uint32_t(!image.empty());
    });
}

static_assert(sizeof(CosmicMaterialSource)==216 && sizeof(CosmicMaterialImages)==272 &&
              sizeof(CosmicMaterialOptics)==492 && sizeof(CosmicMaterialAdjustments)==688 &&
              sizeof(CosmicMaterialMappings)==1268 && sizeof(CosmicMaterialPrograms)==1288 &&
              sizeof(CosmicMaterialRefraction)==1328 && sizeof(CosmicMaterialScattering)==1332 &&
              sizeof(CosmicMaterialRetroreflection)==1380 && sizeof(CosmicMaterialStep)==24 && sizeof(CosmicMaterialAffineStep)==48 &&
              baseMapCount==14 && physicalMapCount==11 &&
              materialMapCount==25 && scalarMapCount==5 &&
              uint32_t(MaterialMap::Roughness)==9 && uint32_t(MaterialMap::Shininess)==13);

int32_t cosmic_studio_material_source(const CosmicViewSource* source,uint64_t id,
        CosmicMaterialSource* out,uint32_t size) {
    return protect([&] {
        require(source && source->library && out && (size==sizeof(*out) || size==sizeof(CosmicMaterialImages) ||
                size==sizeof(CosmicMaterialOptics) || size==sizeof(CosmicMaterialAdjustments) ||
                size==sizeof(CosmicMaterialMappings) || size==sizeof(CosmicMaterialPrograms) ||
                size==sizeof(CosmicMaterialRefraction) || size==sizeof(CosmicMaterialScattering) ||
                size==sizeof(CosmicMaterialRetroreflection)),
                "Invalid material source request");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        const auto& native=material->data->native;
        const auto& f=native.factors;
        *out={};
        out->flags=uint32_t(native.present()) | (uint32_t(material->data->frontOnly)<<3) |
                   (uint32_t(native.expressions.baseColorRGBOnly)<<4);
        for (size_t i=0;i<baseMapCount;++i)
            out->lengths[i]=uint32_t(native.maps[i].encoded.size());
        if (size>=sizeof(CosmicMaterialImages)) {
            auto* images=reinterpret_cast<CosmicMaterialImages*>(out);
            for (size_t i=0;i<baseMapCount;++i) images->owners[i]=uint32_t(native.owner(i));
        }
        if (size>=sizeof(CosmicMaterialRetroreflection)) {
            auto* values=reinterpret_cast<CosmicMaterialRetroreflection*>(out);
            constexpr auto slot=size_t(MaterialMap::Retroreflection);
            values->retroreflection=f.physical.retroreflection;
            values->length=uint32_t(native.maps[slot].encoded.size());
            values->owner=uint32_t(native.owner(slot));
            values->sampler=f.physical.samplers[slot-baseMapCount].bits;
            values->bias=f.adjust[slot].bias;
            values->gain=f.adjust[slot].gain;
            const auto t=slot<f.transforms.size() ? f.transforms[slot] : TextureTransform{};
            values->source=t.source;
            std::ranges::copy(t.offset,values->offset);
            std::ranges::copy(t.scale,values->scale);
            values->rotation=t.rotation;
        } else require(!native.requiresExtendedSlots(),
                       "Request extended material controls to preserve this source");
        if (size>=sizeof(CosmicMaterialScattering))
            reinterpret_cast<CosmicMaterialScattering*>(out)->scatterAnisotropy=f.physical.scatterAnisotropy;
        else require(!(f.physical.mask&MaterialOptics::scatterBit),
                     "Request material scattering controls to preserve this source");
        const auto& r=native.expressions.refraction;
        if (size>=sizeof(CosmicMaterialRefraction)) {
            auto* values=reinterpret_cast<CosmicMaterialRefraction*>(out);
            values->mode=r.mode;
            values->iorChannel=r.iorChannel;
            values->filterChannel=r.filterChannel;
            values->iorBias=r.iorAdjust.bias;
            values->iorGain=r.iorAdjust.gain;
            values->filterBias=r.filterAdjust.bias;
            values->filterGain=r.filterAdjust.gain;
            std::ranges::copy(r.filter,values->filter);
        } else require(r==RefractionInputs{} && !native.expressions.has(TextureStep::ior),
                       "Request extended material refraction controls to preserve this source");
        if (size>=sizeof(CosmicMaterialPrograms)) {
            auto* values=reinterpret_cast<CosmicMaterialPrograms*>(out);
            values->stepCount=uint32_t(native.expressions.steps.size());
            values->rotationChannel=native.expressions.rotationChannel;
            values->rotationBias=native.expressions.rotationAdjust.bias;
            values->rotationGain=native.expressions.rotationAdjust.gain;
            values->rotationScale=native.expressions.rotationScale;
        }
        if (size>=sizeof(CosmicMaterialMappings)) {
            auto* values=reinterpret_cast<CosmicMaterialMappings*>(out);
            values->count=uint32_t(f.transforms.size());
            for (size_t i=0;i<std::size(values->source);++i) {
                const auto t=i<f.transforms.size() ? f.transforms[i] : TextureTransform{};
                values->source[i]=t.source;
                std::ranges::copy(t.offset,values->offset+2*i);
                std::ranges::copy(t.scale,values->scale+2*i);
                values->rotation[i]=t.rotation;
            }
        }
        if (size>=sizeof(CosmicMaterialAdjustments)) {
            auto* values=reinterpret_cast<CosmicMaterialAdjustments*>(out);
            values->halo=f.halo;
            for (size_t i=0;i<std::size(values->bias);++i) {
                values->bias[i]=f.adjust[i].bias;
                values->gain[i]=f.adjust[i].gain;
            }
        }
        if (size>=sizeof(CosmicMaterialOptics)) {
            auto* optics=reinterpret_cast<CosmicMaterialOptics*>(out);
            optics->mask=f.physical.mask;
            for (size_t i=0;i<std::size(optics->lengths);++i) {
                optics->lengths[i]=uint32_t(native.maps[i+baseMapCount].encoded.size());
                optics->owners[i]=uint32_t(native.owner(i+baseMapCount));
                optics->samplers[i]=f.physical.samplers[i].bits;
            }
            size_t index{};
            for (auto member:opticalFactors)
                for (auto factor:f.physical.*member) optics->factors[index++]=factor;
        }
        std::ranges::copy(f.color,out->color);
        std::ranges::copy(f.finish,out->finish);
        out->normalScale=f.normalScale;
        out->visibility=f.visibility;
        out->coat=f.film.coat;
        out->coatRoughness=f.film.roughness;
        out->coatNormalScale=f.film.normalScale;
        out->transmission=f.film.transmission;
        out->ior=f.film.ior;
        out->coatSampler=f.film.strengthMap.bits;
        out->coatRoughnessSampler=f.film.roughnessMap.bits;
        out->coatNormalSampler=f.film.normalMap.bits;
        out->transmissionSampler=f.film.transmissionMap.bits;
        for (size_t i=0;i<scalarMapCount;++i) {
            const auto& binding=f.scalarBindings[i];
            if (binding.constant) {
                require(i<2 && out->lengths[uint32_t(MaterialMap::Roughness)+i]==0,
                        "A scalar factor cannot also reference an image");
                out->flags|=2u<<i;
            }
            out->channel[i]=binding.channel;
            out->invert[i]=uint32_t(binding.invert);
            out->sampler[i]=binding.sampler.bits;
            out->scale[i]=binding.scale;
        }
    });
}

static int32_t materialProgram(const CosmicViewSource* source,uint64_t id,
        void* steps,uint32_t count,uint32_t stepSize,bool extended) {
    return protect([&] {
        require(source && source->library && steps && count && count<=TextureExpressions::maxSteps &&
                (stepSize==sizeof(CosmicMaterialStep) || stepSize==sizeof(CosmicMaterialAffineStep)),
                "Invalid material program request");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        const auto& native=material->data->native;
        require(native.expressions.steps.size()==count,"Material program length changed");
        require(extended || !native.requiresExtendedSlots(),
                "Extended material slots require the V2 texture program");
        uint32_t operand=materialMapCount;
        auto* destination=static_cast<uint8_t*>(steps);
        for (const auto& step:native.expressions.steps) {
            const auto rest=step.restAffine();
            require(rest==cosmic::TextureStep::identity || stepSize==sizeof(CosmicMaterialAffineStep),
                    "The material program requires affine texture inputs");
            CosmicMaterialAffineStep value{};
            const auto target=!extended && step.target>=materialMapCount ? step.target-1 : step.target;
            value.input={target,step.op,step.sampler.bits,0,0,step.opacity};
            std::ranges::copy(rest,value.affine);
            if (step.op==TextureStep::sample) {
                value.input.length=uint32_t(native.maps.at(operand).encoded.size());
                value.input.owner=uint32_t(native.owner(operand++));
                if (!extended && value.input.owner>=materialMapCount) --value.input.owner;
            }
            std::memcpy(destination,&value,stepSize);
            destination+=stepSize;
        }
    });
}

int32_t cosmic_studio_material_program_v1(const CosmicViewSource* source,uint64_t id,
        void* steps,uint32_t count,uint32_t stepSize) {
    return materialProgram(source,id,steps,count,stepSize,false);
}
int32_t cosmic_studio_material_program_v2(const CosmicViewSource* source,uint64_t id,
        void* steps,uint32_t count,uint32_t stepSize) {
    return materialProgram(source,id,steps,count,stepSize,true);
}

int32_t cosmic_studio_material_image_v2(const CosmicViewSource* source,uint64_t id,
        uint32_t map,uint8_t* encoded,uint32_t bytes) {
    return protect([&] {
        require(source && source->library && encoded && bytes,
                "Invalid material image request");
        const auto* material=source->library->material(id);
        require(material && material->data && !material->data->decal,"Choose a material other than a decal");
        require(map<material->data->native.maps.size(),"Invalid material image index");
        const auto& image=material->data->native.maps[map].encoded;
        require(image.size()==bytes,"Material image length changed");
        std::ranges::copy(image,encoded);
    });
}

int32_t cosmic_studio_material_image(const CosmicViewSource* source,uint64_t id,
        uint32_t map,uint8_t* encoded,uint32_t bytes) {
    // The first V1 expression operand was at index 24.
    if (map>=uint32_t(MaterialMap::Retroreflection) && map<UINT32_MAX) ++map;
    return cosmic_studio_material_image_v2(source,id,map,encoded,bytes);
}

int32_t cosmic_studio_material_extent_v2(const uint8_t* encoded,uint32_t bytes,
        uint32_t* width,uint32_t* height,uint32_t* format,uint32_t* componentBits) {
    uint32_t redGreen{};
    return cosmic_studio_material_extent_v3(encoded,bytes,width,height,format,componentBits,&redGreen);
}

int32_t cosmic_studio_material_extent_v3(const uint8_t* encoded,uint32_t bytes,
        uint32_t* width,uint32_t* height,uint32_t* format,uint32_t* componentBits,uint32_t* redGreen) {
    uint32_t floating{};
    return cosmic_studio_material_extent_v4(encoded,bytes,width,height,format,componentBits,redGreen,&floating);
}

int32_t cosmic_studio_material_extent_v4(const uint8_t* encoded,uint32_t bytes,
        uint32_t* width,uint32_t* height,uint32_t* format,uint32_t* componentBits,uint32_t* redGreen,uint32_t* floating) {
    return protect([&] {
        require(encoded && bytes && bytes<=content::detail::maxImage && width && height && format &&
                componentBits && redGreen && floating,"Invalid material image metadata request");
        const std::span<const uint8_t> data(encoded,bytes);
        const auto codec=content::detail::textureFormat(data);
        require(codec!=content::detail::TextureFormat::Unknown,"Unknown material texture encoding");
        const auto info=content::detail::textureExtent(data,{});
        *width=info.first;
        *height=info.second;
        *format=uint32_t(codec);
        const auto layout=content::detail::imageLayout(data);
        *componentBits=layout.floating==FloatTexture::Rg32 || layout.floating==FloatTexture::Rgba32
            ? 32 : layout.wide ? 16 : 8;
        *redGreen=uint32_t(layout.redGreen);
        *floating=uint32_t(layout.floating!=FloatTexture::None);
    });
}

int32_t cosmic_studio_material_extent(const uint8_t* encoded,uint32_t bytes,
        uint32_t* width,uint32_t* height,uint32_t* format) {
    return protect([&] {
        require(encoded && bytes && bytes<=content::detail::maxImage && width && height && format,
                "Invalid material image metadata request");
        const auto codec=content::detail::textureFormat({encoded,bytes});
        require(codec==content::detail::TextureFormat::WebP || codec==content::detail::TextureFormat::Ktx2,
                "Expected a WebP or Basis KTX2 texture");
        const auto info=content::detail::textureExtent({encoded,bytes},{});
        *width=info.first;
        *height=info.second;
        *format=codec==content::detail::TextureFormat::WebP ? 3u : 4u;
    });
}

int32_t cosmic_studio_material_input(const uint8_t* encoded,uint32_t bytes,uint32_t sampler,
        uint32_t flags,uint32_t side,uint8_t* rgba,uint32_t count) {
    return protect([&] {
        TextureSampler sampling;
        sampling.bits=sampler;
        require(encoded && bytes && bytes<=content::detail::maxImage && sampling.valid() && flags<=7 &&
                side<=content::ImportOptions::maximumTextureSize && (side==0 ? !rgba : rgba!=nullptr) && count==side*side*4,
                "Invalid material input request");
        content::detail::decodeTexture({encoded,bytes},{rgba,count},side,(flags&1)!=0,(flags&2)!=0,
                                       *std::pmr::new_delete_resource(),{},sampling,(flags&4)!=0);
    });
}

int32_t cosmic_studio_material_input16(const uint8_t* encoded,uint32_t bytes,uint32_t sampler,
        uint32_t flags,uint32_t side,uint16_t* rgba,uint32_t components) {
    return cosmic_studio_material_input16_v2(encoded,bytes,sampler,flags,side,rgba,components,nullptr);
}

int32_t cosmic_studio_material_input16_v2(const uint8_t* encoded,uint32_t bytes,uint32_t sampler,
        uint32_t flags,uint32_t side,uint16_t* rgba,uint32_t components,const float* affine) {
    return protect([&] {
        TextureSampler sampling;
        sampling.bits=sampler;
        require(encoded && bytes && bytes<=content::detail::maxImage && sampling.valid() && flags<=7 &&
                side && side<=content::ImportOptions::maximumTextureSize && rgba && components==side*side*4,"Invalid 16-bit material input request");
        content::detail::decodeTexture16({encoded,bytes},{rgba,components},side,side,(flags&1)!=0,(flags&2)!=0,
                                         *std::pmr::new_delete_resource(),{},sampling,{affine,affine ? 6u : 0u},(flags&4)!=0);
    });
}

int32_t cosmic_studio_material_input_float(const uint8_t* encoded,uint32_t bytes,uint32_t sampler,
        uint32_t flags,uint32_t side,float* rgba,uint32_t components,const float* affine) {
    return protect([&] {
        TextureSampler sampling;
        sampling.bits=sampler;
        require(encoded && bytes && bytes<=content::detail::maxImage && sampling.valid() && flags<=7 &&
                side && side<=content::ImportOptions::maximumTextureSize && rgba && components==side*side*4,
                "Invalid floating material input request");
        content::detail::decodeTextureFloat({encoded,bytes},{rgba,components},side,side,(flags&1)!=0,(flags&2)!=0,
                                            *std::pmr::new_delete_resource(),{},sampling,
                                            {affine,affine ? 6u : 0u},(flags&4)!=0);
    });
}

int32_t cosmic_studio_material_layer_v1(float* under,const float* over,uint32_t first,uint32_t count,
        uint32_t side,uint32_t width,uint32_t height,uint32_t instruction,uint32_t op,float opacity) {
    return cosmic_studio_material_layer_v2(under,over,first,count,side,width,height,instruction,op,opacity,0,nullptr);
}

int32_t cosmic_studio_material_layer_v2(float* under,const float* over,uint32_t first,uint32_t count,
        uint32_t side,uint32_t width,uint32_t height,uint32_t instruction,uint32_t op,float opacity,
        uint32_t sampler,const float* affine) {
    return protect([&] {
        const auto flags=op&(TextureStep::isolated|TextureStep::reverse);
        const auto mode=op^flags;
        require(under && over && side && side<=content::ImportOptions::maximumTextureSize &&
                first<side*side && count && count<=side*side-first &&
                width && height && width<=content::detail::maxTextureSide && height<=content::detail::maxTextureSide &&
                instruction<TextureExpressions::maxSteps && mode>=TextureStep::firstBlend && mode<=TextureStep::lastBlend &&
                flags!=(TextureStep::isolated|TextureStep::reverse) && opacity>0 && opacity<=1,
                "Invalid material layer preview");
        TextureStep sampled;
        if (affine) {
            std::copy_n(affine,sampled.affine.size(),sampled.affine.begin());
            sampled.sampler.bits=sampler;
            require(sampled.sampler.valid() && std::ranges::all_of(sampled.affine,[](float v) {
                return std::isfinite(v) && std::abs(v)<=std::numeric_limits<float>::max()/4;
            }),"Invalid layer preview transform");
        }
        static_assert(sizeof(glm::vec4)==4*sizeof(float));
        for (uint32_t i=0;i<count;++i) {
            glm::vec4 a(0),b;
            if (!(flags&TextureStep::isolated)) std::memcpy(&a,under+4*i,sizeof(a));
            std::memcpy(&b,over+4*i,sizeof(b));
            const auto seed=mode==7 ? content::detail::layerSeed(first+i,side,width,height,instruction,&sampled) : 0u;
            const auto value=content::detail::blendLayer(a,b,op,opacity,seed);
            std::memcpy(under+4*i,&value,sizeof(value));
        }
    });
}

int32_t cosmic_studio_material_check(const uint32_t* code,uint32_t words,uint32_t side,
        const float* inputs,uint32_t inputCount,float* results,uint32_t outputCount,uint32_t validation) {
    return protect([&] {
        require(code && words>=5 && words<=262144 && *code==0x07230203 && side>=8 && side<=256 &&
                inputs && inputCount>=4 && inputCount<=64*side*side*4 && results && outputCount==12*side*side,
                "Invalid material comparison");
        cosmicStudioMaterialCheck({code,words},side,{inputs,inputCount},{results,outputCount},validation!=0);
    });
}

int32_t cosmic_studio_prepare_revision(CosmicLoad* load, const uint8_t* prior, uint32_t priorBytes,
        const uint8_t* recipe, uint32_t recipeBytes, uint8_t* digest) {
    return protect([&] {
        require(load && prior && recipe && recipeBytes && recipeBytes<=cosmic::content::LoadStats::recipeCapacity && digest,
                "Missing library revision");
        load->start();
        const auto files=load->previous->files();
        require(!files.empty() && files.front().size==priorBytes &&
                content::Digest::compute({reinterpret_cast<const char*>(prior),priorBytes})==files.front().digest,
                "The saved recipe changed. Reload assets before editing it");
        load->recipe.assign(reinterpret_cast<const char*>(recipe),recipeBytes);
        auto revision=load->rebuild();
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
    return cosmic_view_create_v2(flags,cache,application,nullptr,output);
}

int32_t cosmic_view_create_v2(uint32_t flags,const char* cache,const char* application,
                              const char* assets,CosmicViewport** output) {
    return protect([&] {
        require(application && *application && output,"Missing application directory or view destination");
        *output=new CosmicViewport(flags,cache ? pathOf(cache) : std::filesystem::path{},pathOf(application),
                                   assets ? pathOf(assets) : std::filesystem::path{});
    });
}

int32_t cosmic_validate_frame_program(const char* source) {
    return protect([&] {
        require(source && *source,"Missing frame pass input");
        (void)cosmic::FrameProgram::load(pathOf(source));
    });
}

int32_t cosmic_bake_panorama(const char* source,const char* destination) {
    return protect([&] {
        require(source && *source && destination && *destination,"Missing panorama input or output");
        auto env=cosmic::bakePanorama(pathOf(source));
        cosmic::writePanorama(env,pathOf(destination));
    });
}

static int32_t syncViewport(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* gesture,
                            const CosmicViewMotion* animation, uint64_t gameOrigin, bool timeline, CosmicViewSource** source,
                            const CosmicViewDrag* roots=nullptr,uint32_t count=0) {
    static_assert(sizeof(CosmicViewDrag)==96 && sizeof(CosmicViewMotion)==40 && sizeof(content::CharacterFrame)==72);
    return accessScene(owner,[&](Session& session) {
        require(view && source && gesture,"Missing viewport input or source destination");
        require(count<=scene::Document::maxObjects && (!count || (roots && gesture->object && !timeline)),
                "Invalid viewport selection");
        require(bool(owner->character)==bool(animation),"Animation inputs must match the character project");
        const auto stamp=owner->stamp();
        const bool preview=owner->play && owner->previewLibrary;
        *source=view->sync(session,preview ? owner->previewLibrary : owner->library,stamp,*gesture,
                           preview ? owner->previewCharacter : owner->character,animation,gameOrigin,timeline,
                           {roots,count}).release();
        view->observe(owner->telemetry,stamp);
    });
}

int32_t cosmic_view_sync_game(CosmicRuntime* owner, CosmicViewport* view, const CosmicViewDrag* gesture,
                              const CosmicViewMotion* animation, uint64_t gameOrigin, CosmicViewSource** source) {
    return syncViewport(owner,view,gesture,animation,gameOrigin,false,source);
}

int32_t cosmic_view_sync_selection(CosmicRuntime* owner,CosmicViewport* view,const CosmicViewDrag* active,
        const CosmicViewDrag* roots,uint32_t count,const CosmicViewMotion* animation,uint64_t gameOrigin,CosmicViewSource** source) {
    return syncViewport(owner,view,active,animation,gameOrigin,false,source,roots,count);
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
        view->previewLighting(stamp,readLighting(settings,bytes,view->lightingSettings()));
    });
}

int32_t cosmic_view_preview_particles(CosmicViewport* view,CosmicStamp stamp,uint64_t id,
                                      const CosmicParticleState* state,uint32_t bytes) {
    return protect([&] {
        require(view && state && bytes==sizeof(*state) && state->present,"Invalid particle preview");
        view->previewParticles(stamp,id,*particleComponent(*state,0));
    });
}

static CosmicViewRequestV2 extendedView(const CosmicViewRequest& request) {
    return {request.width,request.height,request.flags,request.samples,
            {request.orbit,CameraProjection{}.nearClip,CameraProjection{}.farClip,0,0},request.u,request.v};
}
static CosmicViewFrame legacyFrame(const CosmicViewFrameV2& frame) {
    return {frame.stamp,frame.picked,frame.hasCamera,frame.errors,frame.camera.pose};
}

int32_t cosmic_view_draw(CosmicViewport* view, const CosmicViewRequest* request, uint32_t* pixels,
                         uint32_t count, CosmicViewFrame* output) {
    if (!request || !output)
        return protect([&] { require(false,"Missing display buffer or view arguments"); });
    const auto input=extendedView(*request);
    CosmicViewFrameV2 frame{};
    const auto result=cosmic_view_draw_v2(view,&input,pixels,count,&frame);
    if (!result) *output=legacyFrame(frame);
    return result;
}

int32_t cosmic_view_draw_mapped(CosmicViewport* view,const CosmicViewRequest* request,const uint32_t** pixels,
                                uint32_t count,CosmicViewFrame* output) {
    if (pixels) *pixels=nullptr;
    if (!request || !output) return protect([&] { require(false,"Invalid mapped display arguments"); });
    const auto input=extendedView(*request);
    CosmicViewFrameV2 frame{};
    const auto result=cosmic_view_draw_mapped_v2(view,&input,pixels,count,&frame);
    if (!result) *output=legacyFrame(frame);
    return result;
}

int32_t cosmic_view_draw_v2(CosmicViewport* view, const CosmicViewRequestV2* request, uint32_t* pixels,
                            uint32_t count, CosmicViewFrameV2* output) {
    return protect([&] {
        require(view && request && pixels && output,"Missing display buffer or view arguments");
        trace::Binding binding(view->observation(true));
        trace::Span render(trace::Kind::Render);
        *output = view->draw(*request,{pixels,count});
    });
}

int32_t cosmic_view_draw_mapped_v2(CosmicViewport* view, const CosmicViewRequestV2* request, const uint32_t** pixels,
                                   uint32_t count, CosmicViewFrameV2* output) {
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
        require(view && output && (bytes==sizeof(*output) || bytes==offsetof(CosmicViewReadings,requiredLights)),
                "Invalid viewport readings destination");
        const auto readings=view->readings();
        std::memcpy(output,&readings,bytes);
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
        // A gameplay reparent changes the live graph only. Keep the edit
        // document and detached import previews independent of play.
        if (session.playing()) {
            const auto& graph=session.world();
            for (uint32_t i=0;i<count;++i) {
                const auto parent=graph.parent(graph.at(offset+i));
                output[i].parent=parent ? graph.id(parent) : 0;
            }
        }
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

int32_t cosmic_studio_inputs(CosmicStudioControllers* controllers,CosmicPhysicalEvent* output,
                             uint32_t capacity,int32_t renew,uint32_t* count,uint32_t* connected) {
    return protect([&] {
        require(controllers && count && connected,"Missing Studio controller event destination");
        *count=controllers->poll(output,capacity,renew!=0);
        *connected=controllers->count();
    });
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
        require(output && model && *model && (!motion || *motion) && motionLimit && workers && workers<=64 && slots<=4096,
                "Invalid character project, motion file, worker count or slot capacity");
        auto owner=std::make_unique<CosmicRuntime>(pathOf(path),model,workers,true,nullptr,motion ? 0 : motionLimit);
        owner->motionLimit=motionLimit;
        if (motion) {
            owner->motionFile=std::filesystem::absolute(pathOf(motion));
            owner->character=content::Character::openMotion(owner->library,owner->motionFile,motionLimit);
        }
        owner->characterSlots=slots;
        *output=owner.release();
    });
}

int32_t cosmic_character_slots(CosmicRuntime* owner,CosmicStamp stamp,const uint64_t* scripts,uint32_t count,
        const CosmicPoolRule* pools,uint32_t poolCount,uint32_t* slots) {
    return command(owner,stamp,[&](Session& active) {
        require(owner->motion() && count<=Document::maxObjects && bool(scripts)==bool(count) && slots &&
                poolCount<=Document::maxObjects && bool(pools)==bool(poolCount),"Invalid character script definitions");
        const auto demand=characterReservation(active.document(),*owner->motion(),{scripts,count},
                                                {pools,active.playing() ? 0u : poolCount},owner->characterSlots);
        *slots=owner->characterSlots ? owner->characterSlots : demand.slots;
    });
}

int32_t cosmic_character_check(CosmicRuntime* owner,CosmicStamp stamp,const uint64_t* scripts,uint32_t count) {
    return command(owner,stamp,[&](Session& active) {
        require(owner->motion() && count<=Document::maxObjects && bool(scripts)==bool(count),
                "Invalid character script definitions");
        content::Character::requiredSlots(active.document(),{scripts,count},owner->characterSlots,nullptr,owner->motion()->parts(),
                                        nullptr,0,&active.world(),owner->motion()->nodeTracks());
    });
}

int32_t cosmic_character_info(CosmicRuntime* owner,CosmicCharacterInfo* output) {
    static_assert(sizeof(CosmicCharacterInfo)==40);
    return accessScene(owner,[&](Session&) {
        require(output,"Missing character info destination");
        *output={};
        if (!owner->motion()) return;
        const auto& asset=*owner->motion();
        const auto& rig=asset.rig();
        *output={asset.parts().empty() ? 0 : asset.parts().front().mesh,asset.motionBytes(),rig.poseBytes(),
                 uint32_t(rig.nodes().size()),uint32_t(rig.joints().size()),uint32_t(rig.clips().size()),owner->characterSlots};
    });
}

int32_t cosmic_character_sources(CosmicRuntime* owner,CosmicCharacterSource* rows,uint32_t capacity,uint32_t* count) {
    static_assert(sizeof(CosmicCharacterSource)==64);
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && count,"Missing character source destination");
        const auto& motion=*owner->motion();
        const auto& rig=motion.rig();
        const auto sources=motion.sources();
        const auto size=std::max(1u,uint32_t(sources.size()));
        *count=size;
        if (!capacity && !rows) return;
        require(rows && capacity>=size,"Character source buffer is too small");
        const content::CharacterSource end{uint32_t(rig.nodes().size()),uint32_t(rig.joints().size()),
                                           uint32_t(rig.clips().size()),uint32_t(motion.parts().size())};
        for (uint32_t i=0;i<size;++i) {
            const auto first=sources.empty() ? content::CharacterSource{} : sources[i];
            const auto next=i+1<size ? sources[i+1] : end;
            // The common parent introduced by composition is outside every
            // authored node range. Only the first boundary skips that node.
            auto& dst=rows[i];
            dst.firstNode=first.firstNode;
            dst.nodes=next.firstNode-first.firstNode-uint32_t(i==0 && size>1);
            dst.firstJoint=first.firstJoint;
            dst.joints=next.firstJoint-first.firstJoint;
            dst.firstClip=first.firstClip;
            dst.clips=next.firstClip-first.firstClip;
            dst.firstPart=first.firstPart;
            dst.parts=next.firstPart-first.firstPart;
            const auto digest=motion.sourceSkeletonDigest(i);
            std::memcpy(dst.skeleton,digest.bytes.data(),digest.bytes.size());
        }
    });
}

int32_t cosmic_character_parts(CosmicRuntime* owner,void* rows,uint32_t capacity,uint32_t* count) {
    static_assert(sizeof(content::CharacterPart)==32 && std::is_trivially_copyable_v<content::CharacterPart>);
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && count,"Missing character parts input");
        const auto parts=owner->motion()->parts();
        *count=uint32_t(parts.size());
        if (!capacity && !rows) return;
        require(rows && capacity>=parts.size(),"Character parts buffer is too small");
        if (!parts.empty()) std::memcpy(rows,parts.data(),parts.size_bytes());
    });
}

int32_t cosmic_character_tracks(CosmicRuntime* owner,void* rows,uint32_t capacity,uint32_t* count) {
    static_assert(sizeof(content::CharacterTrack)==16 && std::is_trivially_copyable_v<content::CharacterTrack>);
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && count,"Missing character track destination");
        const auto tracks=owner->motion()->nodeTracks();
        *count=uint32_t(tracks.size());
        if (!capacity && !rows) return;
        require(rows && capacity>=tracks.size(),"Character track buffer is too small");
        if (!tracks.empty()) std::memcpy(rows,tracks.data(),tracks.size_bytes());
    });
}

static uint64_t animationTarget(const Object& row) {
    if (row.mount && row.mount->controller()) return row.mount->asset;
    return row.mesh ? row.mesh->asset : 0;
}

int32_t cosmic_animation_target(CosmicRuntime* owner,uint64_t id,uint64_t* target) {
    return accessScene(owner,[&](Session& active) {
        require(target,"Missing animation target destination");
        *target=animationTarget(active.document().objects[resolve(active,id).slot]);
    });
}

int32_t cosmic_gameplay_animation_target(uint64_t generation,uint64_t id,uint32_t slot,uint64_t* target) {
    return protect([&] {
        auto& world=managed::Gameplay::current(generation);
        const auto& graph=world.scene.world();
        require(target && graph.id(graph.at(slot))==id,"Expired animation target");
        *target=animationTarget(world.scene.document().objects[slot]);
    });
}

int32_t cosmic_character_estimate(CosmicRuntime* owner,CosmicStamp stamp,const uint64_t* scripts,uint32_t count,
                                  const CosmicPoolRule* pools,uint32_t poolCount,
                                  uint32_t slots,void* output,uint32_t* minimum) {
    static_assert(sizeof(content::CharacterEstimate)==56 && std::is_trivially_copyable_v<content::CharacterEstimate>);
    return command(owner,stamp,[&](Session& active) {
        require(owner->character && count<=Document::maxObjects && bool(scripts)==bool(count) && output && minimum,
                "Invalid character estimate input");
        const auto& rig=*owner->character;
        require(poolCount<=Document::maxObjects && bool(pools)==bool(poolCount),"Invalid character pool definitions");
        const auto demand=characterReservation(active.document(),rig,{scripts,count},
                                                {pools,active.playing() ? 0u : poolCount},slots,false);
        *minimum=demand.slots;
        auto value=rig.estimate(slots ? slots : *minimum);
        value.controllers=demand.controllers;
        std::memcpy(output,&value,sizeof(value));
    });
}

int32_t cosmic_character_bounds(CosmicRuntime* owner,uint32_t clip,double seconds,CosmicBounds* output) {
    return accessScene(owner,[&](Session&) {
        require(owner->character && output,"Character motion required");
        const auto box=clip==animation::none && seconds==0 ? owner->restBounds() :
            owner->character->bounds({clip,seconds});
        const auto count=uint32_t(owner->character->parts().size());
        *output={{box.lower.x,box.lower.y,box.lower.z},{box.upper.x,box.upper.y,box.upper.z},
                 count ? count : uint32_t(owner->character->nodeTracks().size()),count};
    });
}

int32_t cosmic_character_clip(CosmicRuntime* owner,uint32_t index,CosmicCharacterClip* output) {
    static_assert(sizeof(CosmicCharacterClip)==24);
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && output,"Character motion required");
        const auto& rig=owner->motion()->rig();
        require(index<rig.clips().size(),"Unknown animation clip");
        const auto& clip=rig.clips()[index];
        *output={clip.name.c_str(),rig.duration(index),uint32_t(clip.channels.size()),0};
    });
}

int32_t cosmic_character_bones(CosmicRuntime* owner,CosmicBone* output,uint32_t count,uint8_t* digest,uint32_t size) {
    static_assert(sizeof(CosmicBone)==16);
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && output && digest && size==32,"Missing skeleton input");
        const auto& rig=owner->motion()->rig();
        const auto nodes=rig.nodes();
        require(count==nodes.size(),"Skeleton changed during query");
        for (size_t i=0;i<nodes.size();++i)
            output[i]={nodes[i].name.c_str(),nodes[i].parent,nodes[i].matrix ? 2u : 0u};
        for (const auto& joint:rig.joints()) output[joint.node].flags|=1;
        const auto identity=owner->motion()->skeletonDigest();
        std::memcpy(digest,identity.bytes.data(),identity.bytes.size());
    });
}

int32_t cosmic_character_sample(CosmicRuntime* owner,const void* frame,uint32_t node,void* components,
        void* localMatrix,void* modelMatrix,void* capture,uint32_t count) {
    return cosmic_character_sample_v2(owner,frame,node,components,localMatrix,modelMatrix,capture,count,nullptr,0);
}

int32_t cosmic_character_morphs(CosmicRuntime* owner,uint32_t* offsets,uint32_t count,uint32_t* total) {
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && total,"Character motion required");
        const auto& rig=owner->motion()->rig();
        const auto& layout=rig.morphs();
        *total=uint32_t(layout.rest.size());
        if (!offsets && !count) return;
        require(offsets && count==rig.nodes().size()+1,"Wrong morph offset array size");
        if (layout.offsets.empty()) std::fill_n(offsets,count,0u);
        else std::ranges::copy(layout.offsets,offsets);
    });
}

int32_t cosmic_character_parameters(CosmicRuntime* owner,uint32_t* offsets,uint32_t count,uint32_t* total) {
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && total,"Character motion required");
        const auto& rig=owner->motion()->rig();
        const auto parameters=rig.parameters();
        constexpr auto stride=animation::ParameterValue::stride;
        *total=uint32_t(parameters.size())*stride;
        if (!offsets && !count) return;
        require(offsets && count==rig.nodes().size()+1,"Wrong parameter offset array size");
        uint32_t first=0;
        for (uint32_t n=0;n<count;++n) {
            while (first<parameters.size() && parameters[first].node<n) ++first;
            offsets[n]=first*stride;
        }
    });
}

int32_t cosmic_character_morph_order(CosmicRuntime* owner,uint32_t* indices,uint32_t count) {
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && indices,"Character motion and order storage required");
        const auto& layout=owner->motion()->rig().morphs();
        require(count==layout.rest.size(),"Wrong morph order array size");
        for (size_t node=1;node<layout.offsets.size();++node) {
            const auto first=layout.offsets[node-1];
            for (auto i=first;i<layout.offsets[node];++i)
                indices[i]=layout.targetOrder.empty() ? i : first+layout.targetOrder[i];
        }
    });
}

int32_t cosmic_character_sample_v2(CosmicRuntime* owner,const void* frame,uint32_t node,void* components,
        void* localMatrix,void* modelMatrix,void* capture,uint32_t count,float* weights,uint32_t weightCount) {
    // Script callbacks are serialized by the project gate. Do not reenter
    // the session or invoke scripts from this read of the immutable rig.
    return protect([&] {
        require(owner && owner->motion() && frame,"Missing character sample");
        const auto& rig=owner->motion()->rig();
        require(bool(weights)==bool(weightCount),"Missing morph weight storage");
        if (count) {
            require(capture && count==rig.nodes().size() && weightCount==rig.scalarCount(),
                    "Invalid pose capture length");
        } else if (weightCount) {
            require(weightCount==rig.restWeights(node).size(),"Wrong morph weight count");
        } else require(node<rig.nodes().size() && components && localMatrix && modelMatrix,"Invalid bone query");
        content::CharacterFrame sample{};
        std::memcpy(&sample,frame,sizeof(sample));
        const auto cursor=[&](uint32_t clip,uint64_t tick,bool loop) {
            return rig.atTick(clip,tick,120,loop ? animation::Wrap::Loop : animation::Wrap::Clamp);
        };
        if (!owner->scriptPose) owner->scriptPose=std::make_unique<animation::Pose>(rig);
        auto& solver=*owner->scriptPose;
        solver.sample(cursor(sample.firstClip,sample.firstTick,(sample.flags&content::CharacterFrame::firstLoop)!=0),
                      cursor(sample.secondClip,sample.secondTick,(sample.flags&content::CharacterFrame::secondLoop)!=0),sample.mix,
                      sample.layers(rig),{static_cast<animation::Local*>(capture),count},
                      {weights,count ? weightCount : 0u});
        if (!count && weightCount) {
            const auto values=solver.weights().subspan(rig.morphs().offsets[node],weightCount);
            std::ranges::copy(values,weights);
        } else if (!count) {
            std::memcpy(components,&solver.components()[node],sizeof(animation::Local));
            std::memcpy(localMatrix,&solver.locals()[node],sizeof(glm::mat4));
            std::memcpy(modelMatrix,&solver.models()[node],sizeof(glm::mat4));
        }
    });
}

int32_t cosmic_character_clip_digest(CosmicRuntime* owner,uint32_t index,uint8_t* output,uint32_t size) {
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && output && size==32,"Character motion and a 32-byte destination required");
        const auto digest=owner->motion()->clipDigest(index);
        std::memcpy(output,digest.bytes.data(),digest.bytes.size());
    });
}

int32_t cosmic_character_source_clip_digest(CosmicRuntime* owner,uint32_t index,uint8_t* output,uint32_t size) {
    return accessScene(owner,[&](Session&) {
        require(owner->motion() && output && size==32,"Character motion and a 32-byte destination required");
        const auto digest=owner->motion()->sourceClipDigest(index);
        std::memcpy(output,digest.bytes.data(),digest.bytes.size());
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

int32_t cosmic_asset_variants(CosmicRuntime* owner,uint64_t mesh,CosmicMaterialChoice* output,
                              uint32_t capacity,uint32_t* count,uint64_t* group) {
    return accessScene(owner,[&](Session& session) {
        const auto* catalog=session.catalog();
        const auto* asset=catalog ? catalog->find(AssetKind::Mesh,mesh) : nullptr;
        require(asset && count && group && (output || !capacity),"Invalid variant request");
        *group=asset->variantGroup;
        uint64_t required{};
        for (const auto& variant:asset->variants) required+=variant.choices.size();
        require(required<=UINT32_MAX && (!output || capacity>=required),"Insufficient material variant storage");
        *count=uint32_t(required);
        if (!output) return;
        for (const auto& variant:asset->variants) for (const auto& choice:variant.choices)
            *output++={choice.original,choice.material,variant.name.c_str(),variant.index,choice.slot};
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

int32_t cosmic_review_scripts(CosmicRuntime* owner, CosmicStamp stamp,
    const CosmicScriptRule* rules, uint32_t count, uint32_t history, uint64_t offset,
    CosmicScriptIssue* issues, uint32_t capacity, uint32_t stride,
    uint64_t* current, uint64_t* historical, uint64_t* formerValues, uint32_t* written) {
    static_assert(sizeof(CosmicScriptIssue)==32);
    return accessScene(owner,[&](Session& session) {
        requireStamp(*owner,stamp);
        require(history<=1 && (issues || !capacity) && capacity<=Document::maxObjects &&
            stride==sizeof(CosmicScriptIssue) && current && historical && formerValues && written,"Invalid script review page");
        std::vector<ScriptIssue> page(capacity);
        const auto info=session.reviewScripts(session.revision(),readRules(rules,count),history!=0,offset,page);
        *current=info.current;
        *historical=info.historical;
        *formerValues=info.formerValues;
        *written=uint32_t(info.written);
        for (size_t i=0;i<info.written;++i) {
            const auto& row=page[i];
            issues[i]={row.object,row.script,row.field,row.action,uint32_t(row.reason),0};
        }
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

int32_t cosmic_composition_begin(CosmicComposition** output) {
    return protect([&]{
        require(output,"Missing composition destination");
        *output=new CosmicComposition;
    });
}

int32_t cosmic_composition_add(CosmicComposition* stack,const uint8_t* data,uint32_t size,
                               uint64_t offset,const CosmicMatrix* placement,uint32_t flags) {
    return protect([&]{
        require(stack && stack->encoded.empty() && data && size && size<=(64u<<20)-stack->inputBytes &&
                placement && flags<=3 && stack->ranges.size()<Document::maxObjects,"Invalid composition layer or input limit");
        const auto matrix=std::bit_cast<glm::mat4>(*placement);
        if (const auto* error=BodyComponent::rootIssue({1,0,matrix})) throw std::invalid_argument(error);
        auto layer=Document::decode({reinterpret_cast<const char*>(data),size});
        auto& world=stack->document;
        require(layer.objects.size()<=Document::maxObjects-world.objects.size(),"Too many objects across layers");
        require(layer.lastId<=UINT64_MAX-offset,"Layer ID offset overflows its persistent ID range");
        const auto end=offset+layer.lastId;
        const bool first=stack->ranges.empty();
        if (!first && !(flags&2)) {
            require(!layer.physics || layer.physics==world.physics,"Layer physics conflicts with the host");
            require(!layer.environment || layer.environment==world.environment,"Layer environment conflicts with the host");
        }
        for (auto& object:layer.objects) {
            auto& transform=object.transform;
            transform.id+=offset;
            if (transform.parent) transform.parent+=offset;
            else transform.local=matrix*transform.local;
            object.scriptFields=object.scriptFields.mapReferences([offset](ObjectId id){return id+offset;});
            if (!first && !(flags&1)) object.camera.reset();
            if (object.body) {
                auto body=*object.body;
                auto rotate=[&](CosmicVector3 v) {
                    return std::bit_cast<CosmicVector3>(glm::mat3(matrix)*std::bit_cast<glm::vec3>(v));
                };
                body.linear=rotate(body.linear);
                body.angular=rotate(body.angular);
                object.body=BodyComponent(body);
            }
        }
        // A caller discards the detached stack on any exception. No edits to
        // the live session, provider or authored inputs have occurred.
        if (first) {
            world.physics=layer.physics;
            world.environment=layer.environment;
        }
        stack->ranges.emplace_back(offset,end);
        stack->inputBytes+=size;
        if (layer.lastId) world.lastId=std::max(world.lastId,end);
        world.objects.insert(world.objects.end(),std::make_move_iterator(layer.objects.begin()),
                             std::make_move_iterator(layer.objects.end()));
    });
}

int32_t cosmic_composition_encode(CosmicComposition* stack,const uint8_t** data,uint32_t* size) {
    return protect([&]{
        require(stack && !stack->ranges.empty() && data && size,"Missing composition inputs");
        if (stack->encoded.empty()) {
            // Reject overlaps even when the colliding source object is deleted.
            // Reusing its ID could attach a checkpoint to a different district.
            std::ranges::sort(stack->ranges);
            uint64_t high{};
            for (const auto& [start,end]:stack->ranges) {
                if (start==end) continue;
                require(start>=high,"Persistent ID ranges overlap between layers");
                high=end;
            }
            stack->encoded=stack->document.encode();
        }
        require(stack->encoded.size()<=(64u<<20),"Composition exceeds the scene size limit");
        *data=reinterpret_cast<const uint8_t*>(stack->encoded.data());
        *size=uint32_t(stack->encoded.size());
    });
}

void cosmic_composition_close(CosmicComposition* stack) { delete stack; }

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
    return command(owner,stamp,[](Session& active) { (void)managed::playerCamera(active); });
}

int32_t cosmic_level_begin(CosmicRuntime* owner, CosmicStamp stamp, const CosmicLevelLimits* limits,
                           CosmicLevel** output) {
    if (output) *output=nullptr;
    return command(owner,stamp,[&](Session& active) {
        const bool initial=limits && (limits->flags&COSMIC_LEVEL_INITIAL);
        require(output && (initial ? !owner->play : bool(owner->play)),
                initial ? "Initial loading requires edit mode" : "Level loading requires play");
        auto assets=owner->library ? owner->library->stats().payloadBytes : 0;
#ifdef COSMIC_PLAYER
        if (owner->stream) assets=owner->stream->payloadBytes();
#endif
        if (owner->motion()) assets+=owner->motion()->motionBytes();
        std::unique_ptr<CosmicLevel> level(new CosmicLevel{managed::PreparedPlay(active,owner->workerLimit,assets,limits),
                                                         owner->telemetry,trace::current().ids});
        if (owner->motion()) {
            level->characterSlots=owner->characterSlots;
            if (owner->character) level->motion=owner->character;
            else level->motion=owner->indexedMotion;
        }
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
        content::Character::requiredSlots(load->plan.document(),{scripts,count},*load->characterSlots,nullptr,load->motion->parts(),
                                        nullptr,0,nullptr,load->motion->nodeTracks());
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
        require(copy && copy->assets && copy->assets->library && !copy->bytes.empty() && (ids || !count) && count<=128,
                "Indexed export needs a complete game with a packed model library");
        const auto pack=pathOf(assets);
        const auto folder=pack.parent_path();
        std::vector<std::filesystem::path> files{folder/"Game.scene.json"};
        for (uint32_t i=0;i<count;++i) {
            require(ids[i] && ids[i]!=UINT32_MAX && std::find(ids,ids+i,ids[i])==ids+i,"Invalid export level ID");
            files.push_back(folder/"Levels"/(std::to_string(ids[i])+".scene.json"));
        }
        const auto stop=copy->cancellation.get_token();
        if (copy->assets->character)
            copy->assets->character->stageIndexed(pack,folder/"Game.crig",folder/"Game.cindex",files,stop);
        else content::StreamPack::saveGame(*copy->assets->library,pack,folder/"Game.cindex",files,stop);
    });
}

int32_t cosmic_copy_character_scripts(CosmicSceneCopy* copy,const uint64_t* scripts,uint32_t count,
        const CosmicPoolRule* pools,uint32_t poolCount,uint32_t known) {
    return protect([&] {
        require(copy && copy->assets && copy->assets->library && !copy->estimate && known<=1 &&
                count<=Document::maxObjects && bool(scripts)==bool(count) &&
                poolCount<=Document::maxObjects && bool(pools)==bool(poolCount),"Invalid animation estimate configuration");
        if (count) copy->scripts.assign(scripts,scripts+count);
        if (poolCount) copy->pools.assign(pools,pools+poolCount);
        copy->knownScripts=known!=0;
    });
}

int32_t cosmic_copy_character_estimate(CosmicSceneCopy* copy,void* output,uint32_t* slots,uint32_t* ordinal) {
    return protect([&] {
        require(copy && copy->assets && copy->assets->character && copy->estimate && copy->measuredLive &&
                output && slots && ordinal,"Missing character estimate");
        const auto& rig=*copy->assets->character;
        const auto limit=std::max({1u,copy->assets->characterSlots,copy->requiredSlots});
        auto value=rig.estimate(limit);
        value.controllers=copy->controllers;
        *slots=copy->requiredSlots;
        *ordinal=copy->peakLevel;
        std::memcpy(output,&value,sizeof(value));
    });
}

int32_t cosmic_copy_measure(CosmicSceneCopy* copy, const uint8_t* data, uint32_t size) {
    return protect([&] {
        require(copy && copy->plan.complete() && copy->assets && copy->assets->library &&
                bool(data)==bool(size) && size<=64u*1024*1024,"Invalid level measurement");
        const auto token=copy->cancellation.get_token();
        require(!token.stop_requested(),"Level measurement cancelled");
        if (!copy->estimate) copy->estimate=std::make_unique<content::StreamBudget>(copy->assets->library);
        const auto measure=[&](const Document& scene) {
            managed::PlannedPools pools(scene,copy->pools);
            checkLightBudget(scene,*copy->assets->library,pools,token);
            if (copy->assets->character && copy->knownScripts) {
                const auto demand=characterReservation(scene,*copy->assets->character,copy->scripts,pools,
                                                       copy->assets->characterSlots);
                if (demand.slots>copy->requiredSlots ||
                    (demand.slots==copy->requiredSlots && demand.controllers>copy->controllers)) {
                    copy->requiredSlots=demand.slots;
                    copy->controllers=demand.controllers;
                    copy->peakLevel=copy->levels;
                }
            }
            copy->estimate->add(scene,token);
            ++copy->levels;
        };
        if (!data) {
            require(!copy->measuredLive,"The edited scene has already been measured");
            measure(copy->plan.document());
            copy->measuredLive=true;
        } else {
            const auto document=Document::decode({reinterpret_cast<const char*>(data),size});
            measure(document);
        }
    });
}

int32_t cosmic_copy_costs(CosmicSceneCopy* copy, CosmicStreamCosts* output) {
    return cosmic_copy_route_costs(copy,nullptr,0,output);
}

int32_t cosmic_copy_route_costs(CosmicSceneCopy* copy, const uint8_t* routes, uint32_t length, CosmicStreamCosts* output) {
    static_assert(sizeof(CosmicStreamCosts)==64);
    if (output) *output={};
    return protect([&] {
        require(copy && output && copy->estimate && copy->measuredLive,"Estimate the live scene first");
        require(!length || (routes && length<=content::StreamBudget::maxLevels*content::StreamBudget::maxLevels),
                "Invalid indexed level routes");
        const auto slots=copy->assets->character ?
            std::max({1u,copy->assets->characterSlots,copy->requiredSlots}) : 0u;
        const auto plan=copy->estimate->plan(copy->cancellation.get_token(),{routes,length},slots,
                                             copy->assets->character.get());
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
            owner->installedAssets();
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

int32_t cosmic_source_digest(const char* path,uint64_t bytes,uint8_t* result32) {
    return protect([&] {
        require(result32,"Missing file digest output");
        const auto digest=content::Digest::readFile(pathOf(path),bytes);
        std::ranges::copy(digest.bytes,result32);
    });
}

int32_t cosmic_inspect_bindings(const uint8_t* json,uint32_t bytes,char* meshes,uint32_t meshBytes,
                                char* materials,uint32_t materialBytes) {
    return protect([&] {
        require(json && bytes && (meshes || !meshBytes) && (materials || !materialBytes),"Missing binding data");
        content::inspectBindings({json,bytes},{meshes,meshBytes},{materials,materialBytes});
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
            output->triangles = uint32_t(mesh->data->triangleCount());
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
    return command(owner,stamp,[&](Session&) {
        require(output && owner->library,"Import requires an editable library");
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

int32_t cosmic_model_image_light(CosmicRuntime* owner, uint32_t index, uint64_t* output) {
    return accessScene(owner,[&](Session&) {
        require(owner->library && output && index<owner->library->models().size(),"Invalid model index");
        *output=owner->library->models()[index].imageLight;
    });
}

int32_t cosmic_library_image_lights(CosmicRuntime* owner, uint64_t* ids, uint32_t capacity, uint32_t* count) {
    return accessScene(owner,[&](Session&) {
        require(count && (ids || !capacity),"Missing image light destination");
        const auto lights=owner->library ? owner->library->imageLights() : std::span<const content::ImageLight>{};
        *count=uint32_t(lights.size());
        if (!ids) return;
        require(lights.size()<=capacity,"Image light destination is too small");
        for (const auto& light:lights) *ids++=light.id;
    });
}

uint64_t cosmic_prefab_model_light(const CosmicPrefab* prefab) {
    return prefab ? prefab->modelLight : 0;
}

int32_t cosmic_load_read_model(CosmicLoad* load, uint32_t index, CosmicPrefab** assembly) {
    if (assembly) *assembly=nullptr;
    return protect([&] {
        require(load && assembly,"Missing model request or output");
        load->start();
        auto value=content::Loader(1).readModel(load->path,*load->previous,index,load->cancellation.get_token());
        *assembly=new CosmicPrefab(std::move(value));
        (*assembly)->modelLight=load->previous->models()[index].imageLight;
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

int32_t cosmic_load_model_budget(const CosmicLoad* load,CosmicModelBudget* output) {
    if (output) *output={};
    return protect([&] {
        require(load && output && load->previous && load->candidate && !load->consumed && !load->recipe.empty(),
                "Missing prepared model budget");
        const auto& stats=load->candidate->stats();
        *output={load->previous->stats().payloadBytes,stats.payloadBytes,stats.cookedBytes,
                 stats.resourceBytes,stats.resourceCapacity,stats.chartBytes,stats.chartCapacity,
                 stats.geometryStreams,stats.pixelStreams};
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
    return cosmic_object_profiled(owner,id,slot,output,nullptr);
}

static CosmicObject describeObject(const Session& session,Entity entity,CosmicLightProfile* profile) {
    const auto& graph=session.world();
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
    if (profile) *profile={};
    if (object.light) {
        parts.flags |= 2;
        parts.red = object.light->intensity.x;
        parts.green = object.light->intensity.y;
        parts.blue = object.light->intensity.z;
        parts.range = object.light->range;
        parts.radius = object.light->radius;
        if (profile)
            *profile=lightProfile(*object.light);
    }
    const auto flags=session.visibilityFlags();
    return {graph.id(entity),parent ? graph.id(parent) : 0,parts,
               uint32_t(object.scripts.size()),flags.empty() ? 0u : uint32_t(flags[entity.slot]),
               std::bit_cast<CosmicMatrix>(graph.local(entity)),
               std::bit_cast<CosmicMatrix>(graph.world(entity)),object.name.c_str(),object.scripts.data(),object.body.get()};
}

int32_t cosmic_object_profiled(CosmicRuntime* owner, uint64_t id, uint32_t slot, CosmicObject* output,
                               CosmicLightProfile* profile) {
    return cosmic_object_v2(owner,id,slot,output,profile,nullptr);
}

int32_t cosmic_object_v2(CosmicRuntime* owner,uint64_t id,uint32_t slot,CosmicObject* output,
                         CosmicLightProfile* profile,CosmicCameraProfile* lens) {
    return cosmic_object_v3(owner,id,slot,output,profile,lens,nullptr,0);
}

int32_t cosmic_object_v3(CosmicRuntime* owner,uint64_t id,uint32_t slot,CosmicObject* output,
                         CosmicLightProfile* profile,CosmicCameraProfile* lens,CosmicParticleState* particles,uint32_t bytes) {
    return accessScene(owner,[&](Session& session) {
        require(output,"Missing object output");
        require(!particles || bytes==sizeof(*particles),"Invalid particle state size");
        const auto& graph = session.world();
        const auto entity = id ? resolve(session,id) : graph.at(slot);
        *output=describeObject(session,entity,profile);
        if (particles) *particles=readParticles(session,entity);
        if (lens) {
            const auto& camera=session.document().objects[entity.slot].camera;
            *lens=camera ? cameraProfile(*camera) : CosmicCameraProfile{};
        }
    });
}

int32_t cosmic_gameplay_calculate(uint64_t generation,uint32_t count,uint32_t grain,
    CosmicComputeRange calculate,void* context,uint32_t* lanes) {
    return protect([&] {
        auto& world=managed::Gameplay::current(generation);
        require(calculate && lanes && grain && count<=world.scene.world().size(),"Invalid scene work range");
        const auto chunks=count ? (count-1)/grain+1 : 0;
        *lanes=world.calculate(chunks,[&](size_t block) {
            const auto first=uint32_t(block*grain);
            if (calculate(context,first,std::min(grain,count-first)))
                throw std::runtime_error("Scene computation callback failed");
        });
    });
}

static_assert(sizeof(CosmicGameplayObject)==256 && sizeof(CosmicGameplayEdit)==152);
int32_t cosmic_gameplay_object(uint64_t generation,uint64_t id,uint32_t slot,CosmicGameplayObject* output) {
    return protect([&] {
        require(output,"Missing gameplay object output");
        auto& world=managed::Gameplay::current(generation);
        const auto& session=world.scene;
        const auto& graph=session.world();
        auto entity=id ? graph.find(id) : slot<graph.size() ? graph.at(slot) : Entity{};
        if (!entity) { *output={}; return; }
        const auto members=session.playMembership();
        output->object=describeObject(session,entity,&output->profile);
        if (session.document().objects[entity.slot].particles) output->object.components.flags|=128;
        output->firstBinding=world.firstBinding(entity);
        output->source=session.playSource(entity).transform.id;
        output->member=members.empty() ? Session::ordinarySlot : members[entity.slot];
        output->slot=entity.slot;
    });
}

int32_t cosmic_read_particles(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,CosmicParticleState* state,uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        require(state && bytes==sizeof(*state),"Invalid particle destination or size");
        *state=readParticles(session,resolve(session,id));
    });
}

int32_t cosmic_check_particles(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,const CosmicParticleState* state,
                               uint32_t bytes,uint32_t* total) {
    return command(owner,stamp,[&](Session& session) {
        require(state && bytes==sizeof(*state) && total,"Invalid particle settings or size");
        const auto target=resolve(session,id);
        auto budget=session.particleBudget();
        budget.release(session.particleCost(target,session.document().objects[target.slot].particles));
        budget.reserve(session.particleCost(target,particleComponent(*state,0)));
        *total=uint32_t(budget.particles);
    });
}

int32_t cosmic_set_particles(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,const CosmicParticleState* state,uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        require(state && bytes==sizeof(*state),"Invalid particle settings or size");
        session.setParticles(session.revision(),resolve(session,id),particleComponent(*state,0));
    });
}

int32_t cosmic_gameplay_particles(uint64_t generation,uint64_t id,uint32_t slot,uint32_t operation,
                                  CosmicParticleState* state,uint32_t bytes) {
    return protect([&] {
        auto& world=managed::Gameplay::current(generation);
        const auto& graph=world.scene.world();
        const auto target=graph.at(slot);
        require(graph.id(target)==id && state && bytes==sizeof(*state),"Invalid particle target, settings or size");
        if (operation==COSMIC_PARTICLE_READ) {
            *state=readParticles(world.scene,target);
            return;
        }
        if (operation==COSMIC_PARTICLE_CLEAR) return world.stageParticles(target,{});
        if (operation==COSMIC_PARTICLE_SET) return world.stageParticles(target,particleComponent(*state,world.tick));
        const auto& prior=world.particles(target);
        if (operation==COSMIC_PARTICLE_UPDATE) {
            auto next=particleComponent(*state,world.tick);
            require(bool(next),"Missing particle emitter");
            if (prior) {
                auto copy=*prior;
                copy.emitter=next->emitter;
                next=ParticleComponent(copy);
            }
            return world.stageParticles(target,std::move(next));
        }
        require(bool(prior),"Gameplay object has no particle emitter");
        auto next=prior->at(world.tick,world.scene.activationTick(slot));
        switch (operation) {
        case COSMIC_PARTICLE_PLAY:
            next.playback=ParticlePlayback::Playing;
            break;
        case COSMIC_PARTICLE_PAUSE:
            if (next.playback==ParticlePlayback::Stopped) return;
            next.playback=ParticlePlayback::Paused;
            break;
        case COSMIC_PARTICLE_STOP:
            next.age=0;
            next.playback=ParticlePlayback::Stopped;
            break;
        case COSMIC_PARTICLE_RESTART:
            next.age=0;
            next.playback=ParticlePlayback::Playing;
            break;
        default: throw std::invalid_argument("Unknown particle command");
        }
        world.stageParticles(target,ParticleComponent(next));
    });
}

static_assert(sizeof(CosmicCameraProfile)==40);
uint32_t cosmic_camera_profile_version() { return 1; }
uint32_t cosmic_particle_profile_version() { return 1; }

int32_t cosmic_gameplay_camera(uint64_t generation,uint64_t id,uint32_t slot,CosmicCameraProfile* output) {
    return protect([&] {
        auto& world=managed::Gameplay::current(generation);
        const auto& graph=world.scene.world();
        require(output && graph.id(graph.at(slot))==id,"Expired gameplay camera");
        const auto& camera=world.scene.document().objects[slot].camera;
        require(bool(camera),"Gameplay object has no camera");
        *output=cameraProfile(*camera);
    });
}

int32_t cosmic_gameplay_set_camera(uint64_t generation,uint64_t id,uint32_t slot,float fov,
                                  const CosmicCameraProfile* profile) {
    return protect([&] {
        auto& world=managed::Gameplay::current(generation);
        const auto& graph=world.scene.world();
        const auto target=graph.at(slot);
        require(profile && graph.id(target)==id,"Expired gameplay camera");
        const auto camera=readCamera(fov,*profile);
        world.remember(target);
        world.visual(target).camera=camera;
    });
}

int32_t cosmic_gameplay_edit(uint64_t generation,const CosmicGameplayEdit* edit) {
    return protect([&] {
        require(edit,"Missing gameplay command");
        auto& world=managed::Gameplay::current(generation);
        const auto& session=world.scene;
        const auto& graph=session.world();
        const auto target=graph.at(edit->slot);
        require(graph.id(target)==edit->id,"Expired gameplay target");
        const auto& original=session.document().objects[edit->slot];
        const auto members=session.playMembership();
        const auto instance=members.empty() ? Session::ordinarySlot : members[edit->slot];
        const auto requirePose=[&] {
            require(!original.body,"Use physics commands to move a body");
        };
        switch (edit->operation) {
        case COSMIC_GAME_LOCAL:
        case COSMIC_GAME_WORLD:
            requirePose();
            world.remember(target);
            world.pose(target,std::bit_cast<glm::mat4>(edit->matrix),edit->operation==COSMIC_GAME_WORLD);
            break;
        case COSMIC_GAME_PARENT:
        case COSMIC_GAME_KEEP_WORLD: {
            requirePose();
            const auto parent=graph.find(edit->target);
            require(!edit->target || parent,"Unknown gameplay parent");
            require(target!=parent,"An object cannot parent itself");
            require(instance==Session::ordinarySlot && (!parent || members.empty() ||
                members[parent.slot]==Session::ordinarySlot),"Cannot reparent a reserved branch");
            world.reparent(target,parent);
            if (edit->operation==COSMIC_GAME_KEEP_WORLD) world.pose(target,graph.world(target),true);
            break;
        }
        case COSMIC_GAME_VISIBLE:
            require(edit->target<=1,"Invalid gameplay visibility");
            require(instance==Session::ordinarySlot || session.playInstances()[instance].rootSlot!=target.slot,
                    "Retire the instance to hide a pool root");
            world.remember(target);
            world.show(target,edit->target!=0);
            break;
        case COSMIC_GAME_MATERIAL: {
            auto& mesh=world.visual(target).mesh;
            require(mesh && edit->index<mesh->materials.size() && edit->target,"Invalid gameplay material slot or ID");
            world.remember(target);
            mesh->materials.replace(edit->index,edit->target);
            break;
        }
        case COSMIC_GAME_MESH:
        case COSMIC_GAME_LIGHT:
        case COSMIC_GAME_CAMERA: {
            const auto flag=edit->operation==COSMIC_GAME_MESH ? 4u : edit->operation==COSMIC_GAME_LIGHT ? 2u : 1u;
            require(!edit->components.flags || edit->components.flags==flag,"Gameplay command edits one component");
            Object value{};
            const auto& priorLamp=world.visual(target).light;
            readComponents(value,edit->components,&edit->profile,nullptr,nullptr,priorLamp ? &*priorLamp : nullptr);
            value.validateComponents();
            if (session.catalog()) session.catalog()->validateBindings(value);
            world.remember(target);
            auto& visual=world.visual(target);
            if (flag==4) visual.mesh=std::move(value.mesh);
            else if (flag==2) visual.light=value.light;
            else if (visual.camera && value.camera)
                visual.camera->verticalFovRadians=value.camera->verticalFovRadians;
            else visual.camera=value.camera;
            break;
        }
        default: throw std::invalid_argument("Unknown gameplay command");
        }
    });
}

int32_t cosmic_gameplay_asset(uint64_t generation,uint32_t kind,uint64_t id) {
    return protect([&] {
        auto* catalog=managed::Gameplay::current(generation).scene.catalog();
        require(kind==uint32_t(AssetKind::Mesh) || kind==uint32_t(AssetKind::Material),"Invalid gameplay asset kind");
        if (catalog && !catalog->find(AssetKind(kind),id))
            throw std::invalid_argument("Unknown gameplay asset "+std::to_string(id));
    });
}

int32_t cosmic_gameplay_restore(uint64_t generation,uint32_t instance) {
    return protect([&] { managed::Gameplay::current(generation).restore(instance); });
}

int32_t cosmic_model_bounds(CosmicRuntime* owner,CosmicStamp stamp,const CosmicPrefab* model,
                             uint64_t mesh,CosmicBounds* output) {
    return command(owner,stamp,[&](Session&) {
        require(output && owner->library && bool(model)!=bool(mesh),"Select one model or imported mesh");
        const auto bounds=[&](AssetId id)->const Bounds& {
            if (owner->character && owner->character->part(id)) return owner->restBounds(id);
            const auto* part=owner->library->mesh(id);
            require(part,"The imported mesh is missing");
            return part->bounds;
        };
        const auto vector=[](glm::vec3 v){return CosmicVector3{v.x,v.y,v.z};};
        if (!model) {
            const auto& box=bounds(mesh);
            *output={vector(box.lower),vector(box.upper),1,1};
            return;
        }
        // Model assemblies are dense, parent first and in placement
        // order. Placement replaces the root transform. No temporary
        // objects, undo entries or ID allocations enter the live world.
        const auto rows=model->value.objects();
        const CosmicRuntime::VisualLookup lookup{owner->restPose(),owner->library.get(),nullptr};
        std::vector<glm::mat4> world(rows.size()+1,glm::mat4(1));
        scene::detail::VisualProjection<true> range(glm::mat4(1));
        uint32_t count=0;
        for (size_t i=0;i<rows.size();++i) {
            const auto& row=rows[i];
            const auto& t=row.transform;
            require(t.id==i+1 && t.parent<t.id && bool(t.parent)==bool(i),"Invalid model hierarchy");
            if (t.parent) world[t.id]=world[t.parent]*t.local;
            if (row.mesh) {
                range.include(scene::detail::visualWorld(world[t.id],*row.mesh,lookup),bounds(row.mesh->asset));
                ++count;
            }
        }
        Bounds box{};
        require(!count || scene::detail::narrow({range.minimum(),range.maximum()},box),
                "Model has no representable visual extent");
        *output={vector(box.lower),vector(box.upper),uint32_t(rows.size()),count};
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
        const CosmicRuntime::VisualLookup lookup{owner->restPose(),owner->library.get(),session.catalog()};
        const auto result = owner->index.measure(session,resolve(session,id),descendants != 0,
                                                 axes,owner->assetRevision,lookup);
        const auto vector = [](glm::vec3 v) { return CosmicVector3{v.x,v.y,v.z}; };
        *output = {vector(result.box.lower),vector(result.box.upper),result.objects,result.meshes};
        owner->bounds.add(key,*output);
    });
}

int32_t cosmic_sample_bounds(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,uint32_t descendants,
                             const CosmicMatrix* frame,uint32_t clip,double seconds,CosmicBounds* output) {
    if (clip==animation::none && seconds==0) return cosmic_bounds(owner,stamp,id,descendants,frame,output);
    return command(owner,stamp,[&](Session& session) {
        require(output && descendants<=1 && owner->character && clip<owner->character->rig().clips().size() &&
                std::isfinite(seconds) && seconds>=0,"Select a character clip and a nonnegative sample time");
        const auto axes=frame ? std::bit_cast<glm::mat4>(*frame) : glm::mat4(1);
        // Keep sampled results separate from the rest-pose hierarchy cache.
        // Repeated placements share one sample per referenced skin part.
        const auto samples=CosmicRuntime::sampleBounds(*owner->character,{clip,seconds});
        const CosmicRuntime::VisualLookup lookup{samples,owner->library.get(),session.catalog()};
        const auto result=measureVisuals(session,resolve(session,id),descendants!=0,axes,lookup);
        const auto vector=[](glm::vec3 v){return CosmicVector3{v.x,v.y,v.z};};
        *output={vector(result.box.lower),vector(result.box.upper),result.objects,result.meshes};
    });
}

int32_t cosmic_collision_geometry(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,uint32_t descendants,
                                  const CosmicMatrix* frame,uint32_t clip,double seconds,CosmicCollisionStream* output) {
    return command(owner,stamp,[&](Session& session) {
        require(output && descendants<=1,"Invalid collision geometry request");
        require(bool(owner->library),"Open the mesh library in the editable project before baking collision");
        const auto axes=frame ? std::bit_cast<glm::mat4>(*frame) : glm::mat4(1);
        managed::collisionGeometry(session,resolve(session,id),descendants!=0,*owner->library,
                                   owner->motion(),axes,{clip,seconds},*output);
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
    return cosmic_create_batch_profiled(owner,stamp,items,count,nullptr,firstId);
}

int32_t cosmic_write_objects(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items, uint32_t count,
                             const CosmicLightProfile* profiles, const CosmicCameraProfile* lenses,
                             uint64_t* firstId, const uint64_t* restored) {
    return cosmic_write_objects_v2(owner,stamp,items,count,profiles,lenses,nullptr,nullptr,0,0,firstId,restored);
}

int32_t cosmic_write_objects_v2(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items, uint32_t count,
                                const CosmicLightProfile* profiles, const CosmicCameraProfile* lenses,
                                const uint32_t* particleRows, const CosmicParticleState* particles,
                                uint32_t particleCount, uint32_t stride, uint64_t* firstId, const uint64_t* restored) {
    return cosmic_write_objects_v3(owner,stamp,items,count,profiles,lenses,particleRows,particles,
                                   particleCount,stride,firstId,restored,nullptr,0);
}

int32_t cosmic_write_objects_v3(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items, uint32_t count,
                                const CosmicLightProfile* profiles, const CosmicCameraProfile* lenses,
                                const uint32_t* particleRows, const CosmicParticleState* particles,
                                uint32_t particleCount, uint32_t stride, uint64_t* firstId, const uint64_t* restored,
                                const uint8_t* placementData,uint32_t placementBytes) {
    return command(owner,stamp,[&](Session& session) {
        require(!placementBytes || (restored && placementData && placementBytes<=Prefab::maxBytes),
                "Placement data requires a valid restoration batch");
        if (restored) require(items && count && count<=Document::maxObjects,"Invalid restoration batch");
        else require(firstId && items && count && count <= 1024,"Expected 1 to 1024 new objects");
        require(!particleCount || (particleRows && particles && stride==sizeof(*particles) &&
                particleCount<=count && particleCount<=ParticleEmitter::maxEmitters),"Invalid particle creation records");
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
            const auto references = item.nameBytes+(size_t(parts.materialCount)+item.scriptCount)*sizeof(AssetId)+
                                    item.fieldCount*sizeof(ScriptField);
            require(references <= remaining,"Creation exceeds undo memory budget");
            remaining -= references;
            auto& row = batch.emplace_back();
            if (item.parentIndex != UINT32_MAX) row.parentIndex = item.parentIndex;
            auto& object = row.object;
            object.transform = {0,item.parent,std::bit_cast<glm::mat4>(item.local)};
            if (item.nameBytes) object.name.assign(item.name,item.nameBytes);
            readComponents(object,parts,profiles ? profiles+(batch.size()-1) : nullptr,
                           lenses ? lenses+(batch.size()-1) : nullptr);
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
        for (uint32_t i=0;i<particleCount;++i) {
            const auto row=particleRows[i];
            require(row<count && (!i || particleRows[i-1]<row) && particles[i].present,
                    "Invalid or repeated particle creation row");
            batch[row].object.particles=particleComponent(particles[i],0);
        }
        if (restored) {
            if (placementBytes) scene::detail::restorePlacementData(batch,
                {reinterpret_cast<const char*>(placementData),placementBytes});
            session.restoreObjects(session.revision(),std::move(batch),{restored,count});
        } else *firstId = session.createBatch(session.revision(),std::move(batch));
    });
}

int32_t cosmic_create_batch_profiled(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                                     uint32_t count, const CosmicLightProfile* profiles, uint64_t* firstId) {
    return cosmic_write_objects(owner,stamp,items,count,profiles,nullptr,firstId,nullptr);
}

int32_t cosmic_restore_mesh(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,const CosmicComponents* mesh,
                            const uint8_t* placementData,uint32_t placementBytes) {
    return command(owner,stamp,[&](Session& session) {
        require(mesh && mesh->flags==4 && placementData && placementBytes && placementBytes<=Prefab::maxBytes,
                "Expected a mesh and its original placement data");
        const auto target=resolve(session,id);
        const auto& original=session.document().objects[target.slot];
        std::array<Creation,1> parts{};
        auto& pending=parts.front().object;
        readComponents(pending,*mesh,nullptr);
        scene::detail::restorePlacementData(parts,{reinterpret_cast<const char*>(placementData),placementBytes},
                                            scene::detail::PlacementPart::Mesh);
        require(pending.mesh && (pending.mesh->motion || !pending.mesh->attributes.empty()),
                "Missing placement mesh properties");
        session.setComponents(session.revision(),target,std::move(pending.mesh),original.camera,original.light);
    });
}

int32_t cosmic_matches_light_details(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,
                                     const uint8_t* placementData,uint32_t placementBytes,uint32_t* matches) {
    return command(owner,stamp,[&](Session& session) {
        const auto& lamp=session.document().objects[resolve(session,id).slot].light;
        require(matches && lamp && (!placementBytes || placementData) && placementBytes<=Prefab::maxBytes,
                "Expected a lamp and its original placement data");
        const auto bytes=placementBytes ? std::string_view(reinterpret_cast<const char*>(placementData),placementBytes)
            : std::string_view{};
        *matches=scene::detail::matchesLightDetails(*lamp,bytes) ? 1u : 0u;
    });
}

int32_t cosmic_restore_light(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,const CosmicComponents* lamp,
                             const CosmicLightProfile* profile,const uint8_t* placementData,uint32_t placementBytes) {
    return command(owner,stamp,[&](Session& session) {
        require(lamp && lamp->flags==2 && profile && (!placementBytes || placementData) &&
                placementBytes<=Prefab::maxBytes,"Expected a light and its original placement profile");
        const auto target=resolve(session,id);
        const auto& original=session.document().objects[target.slot];
        std::array<Creation,1> parts{};
        auto& pending=parts.front().object;
        readComponents(pending,*lamp,profile);
        if (placementBytes)
            scene::detail::restorePlacementData(parts,{reinterpret_cast<const char*>(placementData),placementBytes},
                                                scene::detail::PlacementPart::Light);
        session.setComponents(session.revision(),target,original.mesh,original.camera,pending.light);
    });
}

int32_t cosmic_restore_objects(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                               uint32_t count, const CosmicLightProfile* profiles, const uint64_t* ids) {
    return cosmic_write_objects(owner,stamp,items,count,profiles,nullptr,nullptr,ids);
}

int32_t cosmic_group(CosmicRuntime* owner, CosmicStamp stamp, const char* name, const uint64_t* members,
                     uint32_t count, const CosmicMatrix* pivot, const CosmicRigidBody* body, uint64_t* rootId) {
    return command(owner,stamp,[&](Session& session) {
        require(name && members && rootId && count && count<=session.world().size(),"Invalid scene group members or name");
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

static int32_t encodePrefab(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                            const uint8_t** text, uint32_t* bytes,bool placement) {
    if (encoding) *encoding=nullptr;
    if (text) *text=nullptr;
    if (bytes) *bytes=0;
    return protect([&] {
        require(prefab && encoding && text && bytes,"Missing prefab or encoding output");
        auto* result=new CosmicPrefabEncoding{placement ? scene::detail::placementData(prefab->value) : prefab->value.encode()};
        *text=reinterpret_cast<const uint8_t*>(result->source.data());
        *bytes=uint32_t(result->source.size());
        *encoding=result;
    });
}

int32_t cosmic_prefab_encode(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                             const uint8_t** text, uint32_t* bytes) {
    return encodePrefab(prefab,encoding,text,bytes,false);
}

int32_t cosmic_prefab_placement_data(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                                     const uint8_t** text, uint32_t* bytes) {
    return encodePrefab(prefab,encoding,text,bytes,true);
}

void cosmic_prefab_encoding_close(CosmicPrefabEncoding* encoding) { delete encoding; }
void cosmic_prefab_close(CosmicPrefab* prefab) { delete prefab; }

static_assert(sizeof(CosmicPrefabAsset)==24 && sizeof(CosmicPrefabAssetField)==16 &&
              sizeof(CosmicPrefabConflict)==32 && sizeof(CosmicPrefabChanges)==12);
int32_t cosmic_prefab_remap(CosmicRuntime* owner,CosmicStamp stamp,
        const CosmicPrefab* source,const uint8_t project[16],const uint8_t id[16],
        const CosmicPrefabAsset* maps,uint32_t count,const CosmicPrefabAssetField* fields,uint32_t typed,
        const CosmicScriptRule* rules,uint32_t ruleCount,CosmicPrefab** result) {
    if (result) *result=nullptr;
    return command(owner,stamp,[&](Session& session) {
        require(source && project && id && result && (maps || !count) && (fields || !typed) &&
            typed<=ruleCount && count<=Prefab::maxBytes/sizeof(CosmicPrefabAsset),"Invalid prefab transfer");
        PrefabInfo::Id game,identity;
        std::memcpy(game.data(),project,16);
        std::memcpy(identity.data(),id,16);
        std::vector<PrefabAssetMap> bindings;
        bindings.reserve(count);
        for (uint32_t i=0;i<count;++i) {
            require(!maps[i].reserved,"Invalid prefab mapping data");
            const auto kind=AssetKind(maps[i].kind);
            if (kind==AssetKind::TransformTrack) {
                const auto* motion=owner->motion();
                require(motion && std::ranges::binary_search(motion->nodeTracks(),maps[i].target,
                                                             {},&content::CharacterTrack::id),
                        "Missing destination transform track");
            }
            bindings.push_back({kind,maps[i].source,maps[i].target});
        }
        std::vector<PrefabAssetField> assets;
        assets.reserve(typed);
        for (uint32_t i=0;i<typed;++i)
            assets.push_back({fields[i].script,fields[i].field,AssetKind(fields[i].kind)});
        auto schema=readRules(rules,ruleCount);
        *result=new CosmicPrefab(session.remapPrefab(session.revision(),source->value,game,identity,bindings,assets,schema));
    });
}

int32_t cosmic_prefab_update(CosmicRuntime* owner,CosmicStamp stamp,const uint8_t project[16],
        const CosmicPrefab* before,const CosmicPrefab* after,const uint64_t* roots,uint32_t count,
        const uint64_t* targets,uint32_t targetCount,uint32_t policy,const CosmicScriptRule* rules,uint32_t ruleCount,
        CosmicPrefabConflict* conflicts,uint32_t capacity,CosmicPrefabChanges* result) {
    return command(owner,stamp,[&](Session& session) {
        require(project && before && after && !std::memcmp(project,before->info.project,16) &&
            !std::memcmp(project,after->info.project,16),"Prefab belongs to a different project");
        require(result && roots && count && count<=Document::maxObjects && (targets || !targetCount) &&
            targetCount<=Session::defaultHistoryBudget/sizeof(ObjectId) && (conflicts || !capacity) &&
            capacity<=Session::defaultHistoryBudget/sizeof(PrefabConflict),"Invalid prefab update arguments");
        auto schema=readRules(rules,ruleCount);
        std::vector<PrefabConflict> issues(capacity);
        auto changes=session.updatePrefabs(session.revision(),before->value,after->value,{roots,count},
            {targets,targetCount},PrefabPolicy(policy),issues,schema);
        for (uint32_t i=0;i<std::min(changes.conflicts,capacity);++i) {
            const auto& issue=issues[i];
            conflicts[i]={issue.root,issue.object,issue.script,issue.field,uint32_t(issue.property)};
        }
        *result={changes.objects,changes.conflicts,uint32_t(changes.applied)};
    });
}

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
        if (prefab->modelLight) {
            require(owner->library && std::ranges::any_of(owner->library->models(),[&](const auto& model) {
                return model.info==prefab->value.info() && model.imageLight==prefab->modelLight;
            }),"Model lighting changed. Reopen the model before placing it.");
        }
        const auto added=session.instantiate(session.revision(),prefab->value,items,schema,prefab->modelLight);
        const auto& m=added.migration;
        *result={added.first,added.count,added.stride,{m.objects,m.fields,m.historyValues,m.states}};
    });
}

int32_t cosmic_duplicate(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id) {
    return command(owner,stamp,[&](Session& session) {
        session.duplicate(session.revision(),resolve(session,id));
    });
}

int32_t cosmic_plan_mesh_motion(const uint8_t* json,uint32_t bytes,const CosmicPoolRule* pools,
                               uint32_t poolCount,uint64_t* meshes,uint32_t capacity,uint32_t* count) {
    return protect([&] {
        require(json && bytes && bytes<=(64u<<20) && count && poolCount<=Document::maxObjects &&
                (pools || !poolCount),"Invalid mesh motion plan request");
        const Session scene(Document::decode({reinterpret_cast<const char*>(json),bytes}));
        const auto reserves=managed::ScriptWorld::plan(scene,{pools,poolCount});
        const auto plan=scene::planMotion(scene,reserves);
        *count=uint32_t(plan.size());
        if (!capacity && !meshes) return;
        require(meshes && capacity>=plan.size(),"Mesh motion plan output buffer is too small");
        std::ranges::copy(plan,meshes);
    });
}

int32_t cosmic_read_mesh_motion(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,
                                 uint8_t* json,uint32_t capacity,uint32_t* bytes) {
    return command(owner,stamp,[&](Session& session) {
        const auto& mesh=session.document().objects[resolve(session,id).slot].mesh;
        require(mesh && bytes,"Expected a mesh and motion size destination");
        const auto data=mesh->motion ? mesh->motion->encode() : std::string{};
        *bytes=uint32_t(data.size());
        if (!json && !capacity) return;
        require(json && capacity>=data.size(),"Incomplete mesh motion buffer");
        if (!data.empty()) std::memcpy(json,data.data(),data.size());
    });
}

int32_t cosmic_set_mesh_motion(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,
                                const uint8_t* json,uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        const auto target=resolve(session,id);
        const auto& object=session.document().objects[target.slot];
        require(object.mesh && (!bytes || json),"Expected a mesh and valid motion settings");
        auto mesh=*object.mesh;
        mesh.motion={};
        if (bytes) {
            const auto* asset=owner->library ? owner->library->mesh(mesh.asset) : nullptr;
            require(asset,"Mesh motion needs an editable model library");
            require(!owner->character || !owner->character->part(mesh.asset),
                    "Attach fabric or wind to a rigid mesh, separate from a skeleton-controlled skin");
            auto settings=scene::MeshMotion::decode({reinterpret_cast<const char*>(json),bytes});
            require(settings.pins.empty() || settings.pins.back()<asset->data->vertices.size(),
                    "Pinned vertex is outside this mesh");
            mesh.motion=scene::MotionComponent(std::move(settings));
        }
        session.setComponents(session.revision(),target,std::move(mesh),object.camera,object.light);
    });
}

int32_t cosmic_components(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const CosmicComponents* parts) {
    return cosmic_components_profiled(owner,stamp,id,parts,nullptr);
}

int32_t cosmic_components_profiled(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const CosmicComponents* parts,
                                    const CosmicLightProfile* profile) {
    return cosmic_components_v2(owner,stamp,id,parts,profile,nullptr);
}

int32_t cosmic_components_v2(CosmicRuntime* owner,CosmicStamp stamp,uint64_t id,const CosmicComponents* parts,
                             const CosmicLightProfile* profile,const CosmicCameraProfile* lens) {
    return command(owner,stamp,[&](Session& session) {
        require(parts,"Missing components");
        const auto target = resolve(session,id);
        Object object{};
        readComponents(object,*parts,profile,lens,&session.document().objects[target.slot]);
        const auto& previous=session.document().objects[target.slot];
        const auto& prior=previous.light;
        if (object.light && prior && !profile) {
            object.light->innerRadians=prior->innerRadians;
            object.light->outerRadians=prior->outerRadians;
            object.light->moving=prior->moving;
            object.light->directional=prior->directional;
            object.light->emission=prior->emission;
        }
        session.setComponents(session.revision(),target,std::move(object.mesh),object.camera,object.light);
    });
}

int32_t cosmic_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                             CosmicLightProfile* output) {
    return command(owner,stamp,[&](Session& session) {
        const auto& lamp=session.document().objects[resolve(session,id).slot].light;
        require(output && lamp,"Expected a light and profile destination");
        *output=lightProfile(*lamp);
    });
}

int32_t cosmic_set_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                 const CosmicLightProfile* profile, uint32_t create) {
    return command(owner,stamp,[&](Session& session) {
        require(profile && create<=1,"Invalid light profile");
        const auto target=resolve(session,id);
        const auto& object=session.document().objects[target.slot];
        require(create ? !object.light : bool(object.light),create ? "Object already has a light" : "Expected a light");
        auto lamp=object.light.value_or(scene::PointLight{{500,500,500},10,.08f});
        applyProfile(lamp,*profile);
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
        require(lightingBytes(bytes),"Mismatched scene lighting layout");
        const auto& saved=session.document().environment;
        const auto settings=saved.value_or(EnvironmentSettings{});
        std::memcpy(output,&settings,bytes);
        *present=saved ? 1u : 0u;
    });
}

static void checkLightBinding(const CosmicRuntime& owner,const std::optional<EnvironmentSettings>& settings) {
    if (settings && settings->skyModel==SkyModel::ImageBased)
        require(owner.library && std::ranges::any_of(owner.library->imageLights(),[&](const auto& source) {
            return source.id==settings->panorama;
        }),"The selected image light is missing from the project");
}

int32_t cosmic_set_scene_environment_v2(CosmicRuntime* owner, CosmicStamp stamp,
                                        const CosmicSceneEnvironment* settings, uint32_t bytes) {
    return command(owner,stamp,[&](Session& session) {
        require(lightingBytes(bytes),"Mismatched scene lighting layout");
        std::optional<EnvironmentSettings> next;
        if (settings) next=readLighting(settings,bytes,session.document().environment.value_or(EnvironmentSettings{}));
        checkLightBinding(*owner,next);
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

int32_t cosmic_visual_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicTransform* poses, uint32_t poseCount,
                            const CosmicVisualEdit* parts, uint32_t partCount, const CosmicSceneEnvironment* settings,
                            uint32_t bytes, uint32_t changeEnvironment) {
    return cosmic_visual_batch_v2(owner,stamp,poses,poseCount,parts,partCount,settings,bytes,changeEnvironment,nullptr);
}

int32_t cosmic_visual_batch_v2(CosmicRuntime* owner,CosmicStamp stamp,const CosmicTransform* poses,uint32_t poseCount,
                               const CosmicVisualEdit* parts,uint32_t partCount,const CosmicSceneEnvironment* settings,
                               uint32_t bytes,uint32_t changeEnvironment,const CosmicCameraProfile* lenses) {
    return command(owner,stamp,[&](Session& session) {
        require(!session.playing() && (!poseCount || poses) && (!partCount || parts) &&
                poseCount<=session.world().size() && partCount<=session.world().size() &&
                (poseCount || partCount || changeEnvironment),"Invalid visual edit");
        require(changeEnvironment<=1 && (changeEnvironment || !settings) && lightingBytes(bytes),
                "Invalid environment edit");
        std::optional<EnvironmentSettings> environment;
        if (settings) environment=readLighting(settings,bytes,session.document().environment.value_or(EnvironmentSettings{}));
        std::pmr::vector<Transform> transforms{&owner->edits};
        transforms.reserve(poseCount);
        for (const auto& pose : std::span(poses,poseCount))
            transforms.push_back({pose.id,pose.parent,std::bit_cast<glm::mat4>(pose.local)});
        std::vector<VisualEdit> changes;
        changes.reserve(partCount);
        size_t remaining=Session::defaultHistoryBudget/sizeof(AssetId);
        for (const auto& part : std::span(parts,partCount)) {
            require(!part.reserved && part.components.materialCount<=remaining,"Invalid visual component list");
            remaining-=part.components.materialCount;
            Object object{};
            const auto target=resolve(session,part.id);
            readComponents(object,part.components,&part.profile,lenses ? lenses+changes.size() : nullptr,
                           &session.document().objects[target.slot]);
            changes.push_back({target,std::move(object.mesh),object.camera,object.light});
        }
        if (changeEnvironment) checkLightBinding(*owner,environment);
        session.editVisuals(session.revision(),transforms,std::move(changes),changeEnvironment ? &environment : nullptr);
    });
}

int32_t cosmic_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const uint64_t* scripts, uint32_t count) {
    return command(owner,stamp,[&](Session& session) {
        require(scripts || !count,"Missing script IDs");
        session.setScripts(session.revision(),resolve(session,id),{scripts,count});
    });
}

int32_t cosmic_replace_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const uint64_t* scripts,
                               uint32_t count, const CosmicField* fields, uint32_t fieldCount) {
    return command(owner,stamp,[&](Session& session) {
        require(count<=64 && (!count || scripts),"Invalid script list");
        require(fieldCount<=ScriptFields::maxPerObject && (!fieldCount || fields),"Invalid script overrides");
        std::vector<ScriptField> values;
        values.reserve(fieldCount);
        for (const auto& field : std::span(fields,fieldCount)) values.push_back(managed::readField(field));
        const ScriptFields overrides(std::move(values));
        session.setScripts(session.revision(),resolve(session,id),{scripts,count},&overrides);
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

int32_t cosmic_history(CosmicRuntime* owner, CosmicStamp stamp, uint32_t mode, uint32_t actions,
                       uint64_t bytes, uint32_t size, CosmicHistory* output) {
    static_assert(sizeof(CosmicHistory)==32 && sizeof(size_t)==sizeof(uint64_t));
    return accessScene(owner,[&](Session& session) {
        require(output && size==sizeof(CosmicHistory) && mode<=3,"Invalid history request");
        if (mode) requireStamp(*owner,stamp);
        const auto info=mode==0 ? session.historyStatus() : mode==1 ?
            session.previewHistory(session.revision(),actions,bytes) :
            session.configureHistory(session.revision(),actions,bytes,mode==3);
        *output={info.bytes,info.byteLimit,info.undo,info.redo,info.actionLimit,0};
    });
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
