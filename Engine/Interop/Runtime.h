#pragma once

#include "ScriptABI.h"

// Preview ABI for the optional .NET tools. All strings are UTF-8.
// The managed layer copies borrowed data before the next scene mutation.
// Calls on a given handle must be serialized. Do not reenter from a script.
#if defined(_WIN32) && defined(CosmicNative_EXPORTS)
#define COSMIC_API __declspec(dllexport)
#elif defined(_WIN32)
#define COSMIC_API __declspec(dllimport)
#else
#define COSMIC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CosmicRuntime CosmicRuntime;
typedef struct CosmicLoad CosmicLoad;
typedef struct CosmicSnapshot CosmicSnapshot;
typedef struct CosmicSceneLoad CosmicSceneLoad;
typedef struct CosmicComposition CosmicComposition;
typedef struct CosmicLevel CosmicLevel;
typedef struct CosmicSceneCopy CosmicSceneCopy;
typedef struct CosmicStamp { uint64_t generation, revision, tick; } CosmicStamp;
/* Linear Rec.709 colors, radians for the sun and sky, degrees for bloom.
   Tone maps in order are ACES, AgX, Filmic and Neutral. Sky and metering
   are 0 for panorama/manual, 1 for atmosphere/auto. Distances in meters. */
typedef struct CosmicSceneEnvironment {
    CosmicVector3 sunDirection, sunColor, skyTint;
    float sunLux, skyLux, sunRadius, skyRotation, emissionScale, ev100;
    float whiteBalance, tint, bloom, bloomAngle, vignette, sharpness;
    uint32_t toneMap, skyModel;
    float sourceLux, aerosol, ozone, cloudCoverage, cloudBase, cloudDepth, cloudDensity, windX, windZ;
    float fogDensity, fogBase, fogFalloff, fogRadius, fogAnisotropy;
    CosmicVector3 fogColor, fogCenter;
    float wetness, pooling;
    uint32_t metering;
    float compensation, minEV, maxEV, speedUp, speedDown, localExposure;
    float focusDistance, apertureRadius, shutter;
    // The v2 entry points also accept the legacy 220-byte prefix. Partial
    // lighting edits from such clients preserve the additional fields.
    float shadowDistance;
    uint64_t panorama, framePass;
    float indirectDistance, cloudShadowDistance, rayDistance;
    uint32_t textureMiB, textureUploadKiB, residentTextureSide;
} CosmicSceneEnvironment;
/* Read-only engine diagnostics, all sizes in bytes. Zero gpuSubmission means
   no device sample. A zero GPU or streaming limit means no application cap.
   The driver figures are valid only when gpuReportsBudget is nonzero. */
typedef struct CosmicMemory {
    uint64_t world, objects, tracked, trackedPeak, blocks, allocations, failures;
    uint64_t scratch, scratchPeak, scratchReserved, scratchLimit, scratchRequests, scratchAllocations, scratchFailures;
    uint64_t history, historyLimit, trace, assetPayload, streamActive, streamPeak, streamLimit;
    uint64_t gpuSubmission, gpuWorld, gpuAgeNs, gpuActive, gpuReserved, gpuLimit;
    uint64_t gpuLocal, gpuBudget, gpuReportsBudget, frameLeases;
} CosmicMemory;
/* One marker (field and kind both zero) per attached type, followed by
   saved fields, sorted by script ID, field ID and former kind. The
   current field (target zero) leads aliases of the same ID. Each alias
   maps one old (field,kind) pair directly to a current field on the same
   script. Only current numeric fields supply inclusive finite limits. */
typedef struct CosmicScriptRule {
    uint64_t script;
    uint32_t field, kind;
    double minimum, maximum;
    uint32_t target, reserved;
} CosmicScriptRule;
typedef struct CosmicScriptMigration {
    uint64_t objects, fields, historyValues, states;
} CosmicScriptMigration;
/* Owned by the caller. Identifiers remain valid as historical values
   across stops. Lengths count UTF-8 bytes and exclude any padding.
   Elapsed time is monotonic relative to this project opening. */
enum { COSMIC_PROFILE_PAGE = 128, COSMIC_PROFILE_HISTORY = 2048 };
typedef struct CosmicProfilePage {
    uint64_t next, latest, missed, version;
    uint32_t count, mode;
} CosmicProfilePage;
enum { COSMIC_LOG_PAGE = 32 };
typedef struct CosmicLogEntry {
    uint64_t sequence, nanoseconds;
    uint64_t generation, tick, object, script;
    uint32_t phase, severity, flags, categoryBytes, messageBytes, reserved;
    char category[COSMIC_LOG_CATEGORY], message[COSMIC_LOG_MESSAGE];
} CosmicLogEntry;
typedef struct CosmicLogPage {
    uint64_t next, latest, missed;
    uint32_t count, reserved;
} CosmicLogPage;
typedef struct CosmicFieldEdit {
    uint64_t object, script;
    const CosmicField* fields;
    uint32_t fieldCount, reserved;
} CosmicFieldEdit;
typedef struct CosmicFieldPatch {
    uint64_t object, script;
    const CosmicField* fields;
    const uint32_t* reset;
    uint32_t fieldCount, resetCount;
} CosmicFieldPatch;
typedef struct CosmicStatus {
    CosmicStamp stamp;
    uint64_t selection;
    uint32_t count, flags; /* play=1, undo=2, redo=4, catalog=8, transient level=16 */
    uint32_t assets, reserved;
} CosmicStatus;

typedef struct CosmicAsset {
    uint64_t id;
    const char* name;
    const char* source;
    uint32_t slots, kind; /* mesh=1, material=2, script=3 for references */
} CosmicAsset;

typedef struct CosmicMaterialChoice {
    uint64_t original, material;
    const char* name;
    uint32_t variant, slot;
} CosmicMaterialChoice;

enum {
    COSMIC_CACHE_DISABLED = 0, COSMIC_CACHE_EMPTY = 1, COSMIC_CACHE_HIT = 2,
    COSMIC_CACHE_CHANGED = 3, COSMIC_CACHE_REJECTED = 4, COSMIC_CACHE_UNAVAILABLE = 5
};

typedef struct CosmicLibraryInfo {
    const uint8_t* digest; /* 32 bytes, BLAKE3 */
    uint64_t bytesRead;
    uint32_t files, warnings, textureSize, packed;
    uint32_t reusedMeshes, reusedMaterials, decodedImages;
    float chartDensity;
    uint64_t chartBytes, cookedBytes;
    uint32_t chartsBaked, reserved;
    uint64_t chartScratchPeak, imageScratchPeak;
    uint64_t payloadBytes; /* unique storage across all resources */
    uint32_t geometryStreams, pixelStreams;
    uint64_t hashOnlyBytes;
    uint32_t models, approximate;
    uint32_t cacheState, cacheWriteFailed;
    uint64_t cacheAcceptedBytes, cacheWrittenBytes;
} CosmicLibraryInfo;
// Edit-time model entries refer to the active recipe and its source
// index. Cooked runtime packs omit the model table.
typedef struct CosmicModelInfo {
    uint8_t project[16], id[16];
    const char* name;
    uint32_t file, hasScene, scene, objects, meshes, materials;
} CosmicModelInfo;
typedef struct CosmicModelRequest {
    const char* file;
    const char* stage;
    const char* const* meshes;
    const char* name;
    uint32_t meshCount, hasScene, scene, nameBytes;
    uint8_t project[16], id[16];
} CosmicModelRequest;
typedef struct CosmicModelPreview {
    const uint8_t* recipe;
    const uint8_t* digest;
    uint64_t firstMesh, firstMaterial;
    uint32_t bytes, meshes, materials, files, warnings, reserved;
} CosmicModelPreview;
// Whole-library amounts for the staged model. Payload counts each
// physical stream once, cooked bytes count all logical references.
typedef struct CosmicModelBudget {
    uint64_t previousPayloadBytes, payloadBytes, cookedBytes;
    uint64_t resourceBytes, resourceCapacity, chartBytes, chartCapacity;
    uint32_t geometryStreams, pixelStreams;
} CosmicModelBudget;
typedef int32_t (*CosmicPublishModel)(void* state);

typedef struct CosmicSourceFile {
    const char* path; /* relative to the project root */
    const uint8_t* digest;
    uint64_t size;
} CosmicSourceFile;
typedef struct CosmicOrigin {
    const uint8_t* inputs;
    const uint32_t* files;
    const uint64_t* materials;
    uint32_t fileCount, materialCount;
    uint64_t cookedBytes;
    uint32_t vertices, triangles, chartTexels, mode; /* 0 opaque, 1 masked, 2 decal */
    float lower[3], upper[3]; /* indexed mesh bounds in local space */
    float cutoff;
    uint32_t reserved;
    uint64_t storageOwner; /* first same-kind asset sharing this immutable payload */
} CosmicOrigin;

typedef struct CosmicTransform {
    uint64_t id, parent;
    CosmicMatrix local;
} CosmicTransform;
typedef struct CosmicComponents {
    uint64_t mesh;
    const uint64_t* materials;
    uint32_t materialCount, flags; /* camera=1, point light=2, explicit mesh=4 */
    float fov, red, green, blue, range, radius;
} CosmicComponents;
// Optional angular profile, kept separate for clients with the original
// CosmicComponents layout. Two zero angles with COSMIC_LIGHT_CONE close
// the beam. Without the flag they select a point or parallel source.
enum {
    COSMIC_LIGHT_MOVING = 1u, COSMIC_LIGHT_DIRECTIONAL = 2u,
    COSMIC_LIGHT_RECTANGLE = 4u, COSMIC_LIGHT_SPHERE = 8u, COSMIC_LIGHT_VOLUME = 12u,
    COSMIC_LIGHT_SHAPE_MASK = 12u,
    COSMIC_LIGHT_CONSTANT = 16u, COSMIC_LIGHT_LINEAR = 32u, COSMIC_LIGHT_CUBIC = 48u,
    COSMIC_LIGHT_DECAY_MASK = 48u, COSMIC_LIGHT_NO_SHADOWS = 64u, COSMIC_LIGHT_DISABLED = 128u,
    COSMIC_LIGHT_CONE = 256u
};
typedef struct CosmicLightProfile {
    float innerRadians, outerRadians;
    uint32_t flags;
} CosmicLightProfile;
// Projection and presentation are separate so existing clients retain the
// CosmicComponents and CosmicGameplayEdit layouts. Height zero is perspective.
typedef struct CosmicCameraProfile {
    float nearClip, farClip, orthographicHeight, aspectRatio;
    float x, y, width, height;
    uint32_t output, priority; /* automatic=0, primary=1, overlay=2, disabled=3 */
} CosmicCameraProfile;
// Separate, size-checked particle payload. Clocks use 120 Hz ticks. The
// nonzero present flag distinguishes a stopped emitter from an empty slot.
typedef struct CosmicParticleState {
    uint32_t seed,rate,burst,lifetime,duration,delay,warmup,additive;
    float extent[3],velocity[3],acceleration[3];
    float spread,drag,radius,endRadius;
    float color[4],endColor[4],edge,fade,stretch;
    uint64_t age;
    uint32_t playback,present; /* playing=0, paused=1, stopped=2 */
} CosmicParticleState;
enum CosmicParticleOp {
    COSMIC_PARTICLE_READ, COSMIC_PARTICLE_SET, COSMIC_PARTICLE_UPDATE, COSMIC_PARTICLE_PAUSE,
    COSMIC_PARTICLE_PLAY, COSMIC_PARTICLE_STOP, COSMIC_PARTICLE_RESTART, COSMIC_PARTICLE_CLEAR
};
typedef struct CosmicVisualEdit {
    uint64_t id;
    CosmicComponents components;
    CosmicLightProfile profile;
    uint32_t reserved;
} CosmicVisualEdit;
typedef struct CosmicObject {
    uint64_t id, parent;
    CosmicComponents components;
    uint32_t scriptCount, hidden; /* COSMIC_HIDDEN_SELF | COSMIC_HIDDEN_ANCESTOR */
    CosmicMatrix local, world;
    const char* name;
    const uint64_t* scripts;
    const CosmicRigidBody* body; /* optional, borrowed like the name */
} CosmicObject;

/* Synchronous dispatch only. The existing compact callback ABI stays
   unchanged. Returned pointers borrow immutable data for this phase. */
typedef struct CosmicGameplayObject {
    CosmicObject object;
    CosmicLightProfile profile;
    uint32_t firstBinding;
    uint64_t source;
    uint32_t member,slot;
} CosmicGameplayObject;

enum CosmicGameplayOperation {
    COSMIC_GAME_LOCAL=1,COSMIC_GAME_WORLD,COSMIC_GAME_PARENT,COSMIC_GAME_KEEP_WORLD,
    COSMIC_GAME_VISIBLE,COSMIC_GAME_MESH,COSMIC_GAME_MATERIAL,COSMIC_GAME_LIGHT,COSMIC_GAME_CAMERA
};
typedef struct CosmicGameplayEdit {
    uint32_t slot,operation;
    uint64_t id,target;
    CosmicMatrix matrix;
    CosmicComponents components;
    CosmicLightProfile profile;
    uint32_t index;
} CosmicGameplayEdit;

/* ID zero selects a scene slot. A missing object or end of iteration
   returns success with a zero object ID. Stage edits until commit. */
COSMIC_API int32_t cosmic_gameplay_object(uint64_t generation,uint64_t id,uint32_t slot,CosmicGameplayObject* output);
/* Dispatch non-overlapping ranges on the current world's worker team.
   The callback and context are borrowed until every range has joined.
   No scene access or mutation is available during a worker callback. */
typedef int32_t (*CosmicComputeRange)(void* context,uint32_t first,uint32_t count);
COSMIC_API int32_t cosmic_gameplay_calculate(uint64_t generation,uint32_t count,uint32_t grain,
    CosmicComputeRange calculate,void* context,uint32_t* lanes);
COSMIC_API int32_t cosmic_gameplay_edit(uint64_t generation,const CosmicGameplayEdit* edit);
COSMIC_API uint32_t cosmic_camera_profile_version(void);
COSMIC_API uint32_t cosmic_particle_profile_version(void);
COSMIC_API int32_t cosmic_gameplay_camera(uint64_t generation, uint64_t id, uint32_t slot, CosmicCameraProfile* output);
COSMIC_API int32_t cosmic_gameplay_set_camera(uint64_t generation, uint64_t id, uint32_t slot, float fov,
                                             const CosmicCameraProfile* profile);
// Gameplay object flags include 128 for an emitter. Reads reflect the
// committed phase. Controls apply in call order to the pending state.
COSMIC_API int32_t cosmic_gameplay_particles(uint64_t generation,uint64_t id,uint32_t slot,uint32_t operation,
                                             CosmicParticleState* state,uint32_t bytes);
COSMIC_API int32_t cosmic_gameplay_asset(uint64_t generation,uint32_t kind,uint64_t id);
COSMIC_API int32_t cosmic_gameplay_restore(uint64_t generation,uint32_t instance);

// Input storage is borrowed for this call only. UINT32_MAX means use
// the persistent parent ID. Otherwise the parent is another input row.
// In a creation row, flag 8 resolves mesh with its imported defaults.
// Leave bit 4 clear, materials null and materialCount zero in this mode.
enum { COSMIC_CREATE_IMPORTED_MESH = 8 };
typedef struct CosmicCreation {
    uint64_t parent;
    uint32_t parentIndex, nameBytes;
    const char* name;
    CosmicMatrix local;
    CosmicComponents components;
    const uint64_t* scripts;
    uint32_t scriptCount, reserved;
    const CosmicField* fields;
    uint32_t fieldCount, reservedFields;
    const CosmicRigidBody* body; /* optional, copied during creation */
} CosmicCreation;
// Detached immutable assets. UTF-8 strings and the input table in the
// view live until cosmic_prefab_close. Each input names a former target
// and its first referring object and field. Never bind a target by name.
typedef struct CosmicPrefab CosmicPrefab;
typedef struct CosmicPrefabEncoding CosmicPrefabEncoding;
typedef struct CosmicPrefabInput {
    const char* name;
    const char* source;
    uint64_t object, script;
    uint32_t field, uses;
} CosmicPrefabInput;
typedef struct CosmicPrefabInfo {
    uint8_t project[16], id[16]; /* UUID bytes in network order */
    const char* name;
    const char* root;
    const CosmicPrefabInput* inputs;
    uint32_t inputCount, objects, meshes, scripts, cameras, lights, bodies, reserved;
    CosmicMatrix local;
    uint64_t storageBytes; /* Owned capacities and payloads, excluding allocator overhead */
} CosmicPrefabInfo;
enum { COSMIC_PREFAB_LOCAL = 1, COSMIC_PREFAB_NAME = 2 };
typedef struct CosmicPrefabPlacement {
    uint64_t parent;
    uint32_t flags, nameBytes;
    const char* name;
    CosmicMatrix local;
} CosmicPrefabPlacement;
typedef struct CosmicInstances {
    uint64_t first;
    uint32_t count, stride;
    CosmicScriptMigration migration;
} CosmicInstances;

typedef struct CosmicBodyEdit {
    uint64_t object;
    uint32_t present, reserved; /* 0 removes the body, 1 installs settings */
    CosmicRigidBody settings;
} CosmicBodyEdit;

typedef struct CosmicBounds {
    CosmicVector3 lower, upper;
    uint32_t objects, meshes;
} CosmicBounds;

// Geometry is copied in body-local coordinates for a single scene revision.
// With null buffers the returned counts are safe allocation bounds. A copy
// compacts indexed vertices and reverses mirrored winding. Indices address
// the whole returned vertex stream, with one contiguous range per visual.
typedef struct CosmicCollisionRange {
    uint64_t object;
    uint32_t firstVertex,vertexCount,firstIndex,indexCount;
} CosmicCollisionRange;
typedef struct CosmicCollisionStream {
    CosmicVector3* vertices;
    uint32_t* indices;
    CosmicCollisionRange* ranges;
    uint32_t capacityVertices,capacityIndices,capacityRanges;
    uint32_t verticesWritten,indicesWritten,rangesWritten,objects;
} CosmicCollisionStream;

// Zero denotes success. Copy the thread-local error string immediately.
COSMIC_API uint32_t cosmic_version(void);
// Additional phase-0 flags supported by this host. Treat a missing
// export on older v50 hosts as zero. The v50 call layout is unchanged.
enum { COSMIC_GAMEPLAY_COMMANDS=0x100u };
COSMIC_API uint32_t cosmic_script_options(void);
COSMIC_API const char* cosmic_error(void);
COSMIC_API int32_t cosmic_open(const char* path, const char* catalog, uint32_t workerLimit, CosmicRuntime** output);
COSMIC_API int32_t cosmic_open_library(const char* path, const char* library, uint32_t workerLimit, CosmicRuntime** output);
// A complete character owns one immutable pack and the matching motion.
typedef struct CosmicCharacterInfo {
    uint64_t mesh, motionBytes, solverBytes;
    uint32_t nodes, joints, clips, slots;
} CosmicCharacterInfo;
typedef struct CosmicCharacterSource {
    uint32_t firstNode, nodes, firstJoint, joints, firstPart, parts, firstClip, clips;
    uint8_t skeleton[32];
} CosmicCharacterSource;
typedef struct CosmicCharacterClip {
    const char* name;
    double seconds;
    uint32_t tracks, reserved;
} CosmicCharacterClip;
COSMIC_API int32_t cosmic_open_character(const char* scene, const char* model, const char* motion,
                                        uint64_t motionLimit, uint32_t workers, uint32_t slots, CosmicRuntime** output);
COSMIC_API int32_t cosmic_character_info(CosmicRuntime*, CosmicCharacterInfo*);
COSMIC_API int32_t cosmic_character_sources(CosmicRuntime*, CosmicCharacterSource*, uint32_t capacity, uint32_t* count);
COSMIC_API int32_t cosmic_character_parts(CosmicRuntime*, void* parts, uint32_t capacity, uint32_t* count);
// Transform-only controllers share the mesh identifier domain, but have no
// geometry. Query their records and the effective target on an object.
COSMIC_API int32_t cosmic_character_tracks(CosmicRuntime*, void* tracks, uint32_t capacity, uint32_t* count);
COSMIC_API int32_t cosmic_animation_target(CosmicRuntime*, uint64_t id, uint64_t* target);
COSMIC_API int32_t cosmic_gameplay_animation_target(uint64_t generation, uint64_t id, uint32_t slot, uint64_t* target);
COSMIC_API int32_t cosmic_character_estimate(CosmicRuntime*, CosmicStamp, const uint64_t* scripts, uint32_t count,
    const CosmicPoolRule* pools, uint32_t poolCount, uint32_t slots, void* output, uint32_t* minimum);
// Sorted mesh IDs, including every reserved copy of an authored branch.
COSMIC_API int32_t cosmic_plan_mesh_motion(const uint8_t* json, uint32_t bytes, const CosmicPoolRule* pools,
    uint32_t poolCount, uint64_t* meshes, uint32_t capacity, uint32_t* count);
// Sorted mesh IDs, including every reserved copy of an authored branch.
COSMIC_API int32_t cosmic_plan_mesh_motion(const uint8_t* json, uint32_t bytes, const CosmicPoolRule* pools,
    uint32_t poolCount, uint64_t* meshes, uint32_t capacity, uint32_t* count);
COSMIC_API int32_t cosmic_character_slots(CosmicRuntime*, CosmicStamp, const uint64_t* scripts, uint32_t count,
    const CosmicPoolRule* pools, uint32_t poolCount, uint32_t* slots);
COSMIC_API int32_t cosmic_copy_character_scripts(CosmicSceneCopy*, const uint64_t* scripts, uint32_t count,
    const CosmicPoolRule* pools, uint32_t poolCount, uint32_t known);
COSMIC_API int32_t cosmic_copy_character_estimate(CosmicSceneCopy*, void* output, uint32_t* slots, uint32_t* ordinal);
COSMIC_API int32_t cosmic_character_clip(CosmicRuntime*, uint32_t index, CosmicCharacterClip*);
COSMIC_API int32_t cosmic_character_clip_digest(CosmicRuntime*, uint32_t index, uint8_t* output, uint32_t size);
COSMIC_API int32_t cosmic_character_source_clip_digest(CosmicRuntime*, uint32_t index, uint8_t* output, uint32_t size);
typedef struct CosmicBone {
    const char* name;
    uint32_t parent, flags;
} CosmicBone;
COSMIC_API int32_t cosmic_character_bones(CosmicRuntime*, CosmicBone* output, uint32_t count, uint8_t* digest, uint32_t size);
/* Callback-only query of immutable motion data. Output is TRS, local and model
   matrices for one node, or a full local TRS snapshot for a fade interruption. */
COSMIC_API int32_t cosmic_character_sample(CosmicRuntime*, const void* frame, uint32_t node,
    void* components, void* localMatrix, void* modelMatrix, void* capture, uint32_t count);
/* One offset per rig node plus an end sentinel. Query with no output
   first to learn the total number of weights (zero for ordinary rigs). */
COSMIC_API int32_t cosmic_character_morphs(CosmicRuntime*, uint32_t* offsets, uint32_t count, uint32_t* total);
/* Full checkpoint order, with absolute indices into the sampled array.
   Never changes node-local authoring order in the callback API. */
// Additional captured scalar lanes by node, after the full morph array.
COSMIC_API int32_t cosmic_character_parameters(CosmicRuntime*, uint32_t* offsets, uint32_t count, uint32_t* total);
COSMIC_API int32_t cosmic_character_morph_order(CosmicRuntime*, uint32_t* indices, uint32_t count);
/* With a TRS capture, weights receives the entire sampled weight array.
   Otherwise a nonempty weight output selects the specified node's values. */
COSMIC_API int32_t cosmic_character_sample_v2(CosmicRuntime*, const void* frame, uint32_t node,
    void* components, void* localMatrix, void* modelMatrix, void* capture, uint32_t count,
    float* weights, uint32_t weightCount);
COSMIC_API int32_t cosmic_character_bounds(CosmicRuntime*, uint32_t clip, double seconds, CosmicBounds*);
COSMIC_API int32_t cosmic_character_check(CosmicRuntime*, CosmicStamp, const uint64_t* scripts, uint32_t count);
COSMIC_API int32_t cosmic_level_character(CosmicLevel*, const uint64_t* scripts, uint32_t count);
/* Trusted editable source recipes only. Use a private cache directory
   outside the imported assets. A missing or unusable cache is optional. */
COSMIC_API int32_t cosmic_open_library_cached(const char* path, const char* library, const char* directory,
                                             uint32_t workerLimit, CosmicRuntime** output);
COSMIC_API void cosmic_close(CosmicRuntime* owner);
COSMIC_API int32_t cosmic_status(CosmicRuntime* owner, CosmicStatus* output);
/* Pass capacity 0 and a null entries pointer to query the counters.
   The next cursor is the final copied sequence or after for an empty page. */
COSMIC_API int32_t cosmic_read_log(CosmicRuntime* owner, uint64_t after, CosmicLogEntry* entries,
                                  uint32_t capacity, CosmicLogPage* page);
// Profiling starts off. A control change requires both the scene stamp
// and the profile version from the latest read. No scene revision or
// undo entry is consumed. clear=1 drops samples without reusing IDs.
// Selecting OFF keeps the last samples unless clear is also supplied.
COSMIC_API int32_t cosmic_set_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t version,
                                     uint32_t mode, uint32_t clear);
// A zero capacity returns metadata only. Read at most COSMIC_PROFILE_PAGE
// records after a sequence number obtained on this runtime. Start at 0.
// Missed counts overwritten and explicitly discarded records. Independent
// readers keep their own cursors. Stop and failed ticks retain data.
COSMIC_API int32_t cosmic_read_profile(CosmicRuntime* owner, uint64_t after, CosmicTickSample* entries,
                                      uint32_t capacity, CosmicProfilePage* page);
COSMIC_API int32_t cosmic_read_memory(CosmicRuntime* owner, uint32_t size, CosmicMemory* output);
// JSON pages for the authorized host. An initial read uses session=after=0.
// Up to 64 events, UTF-8 bytes without a terminator. No file or network IO.
COSMIC_API int32_t cosmic_read_telemetry(CosmicRuntime* owner, uint64_t session, uint64_t after,
                                        uint32_t limit, uint8_t* output, uint32_t capacity, uint32_t* written);
COSMIC_API int32_t cosmic_set_telemetry(CosmicRuntime* owner, uint64_t session, uint64_t version,
                                       uint32_t enabled, uint32_t clear);
COSMIC_API int32_t cosmic_asset(CosmicRuntime* owner, uint32_t index, CosmicAsset* output);
/* Request the count with output=NULL and capacity=0. Names have the same lifetime as CosmicAsset fields. */
COSMIC_API int32_t cosmic_asset_variants(CosmicRuntime* owner, uint64_t mesh, CosmicMaterialChoice* output,
                                         uint32_t capacity, uint32_t* count, uint64_t* group);
COSMIC_API int32_t cosmic_asset_users(CosmicRuntime* owner, uint32_t kind, uint64_t id, uint32_t offset,
                                      uint64_t* items, uint32_t capacity, uint32_t* written, uint32_t* next);
COSMIC_API int32_t cosmic_reload_assets(CosmicRuntime* owner, CosmicStamp stamp);
// Review a schema without installing it. A zero-capacity page counts
// conflicts. A nonzero action identifies a retained history command.
typedef struct CosmicScriptIssue {
    uint64_t object, script;
    uint32_t field, action, reason, reserved;
} CosmicScriptIssue;
COSMIC_API int32_t cosmic_review_scripts(CosmicRuntime* owner, CosmicStamp stamp,
    const CosmicScriptRule* rules, uint32_t count, uint32_t history, uint64_t offset,
    CosmicScriptIssue* issues, uint32_t capacity, uint32_t stride,
    uint64_t* current, uint64_t* historical, uint64_t* formerValues, uint32_t* written);
COSMIC_API int32_t cosmic_refresh_scripts(CosmicRuntime* owner, CosmicStamp stamp,
                                         const CosmicScriptRule* rules, uint32_t count);
/* Last successful script refresh or document load, including transformed
   undo records. Counts persist until the next successful refresh/load. */
COSMIC_API int32_t cosmic_script_migration(CosmicRuntime* owner, CosmicScriptMigration* output);
COSMIC_API int32_t cosmic_library_info(CosmicRuntime* owner, CosmicLibraryInfo* output);
COSMIC_API int32_t cosmic_source_file(CosmicRuntime* owner, uint32_t index, CosmicSourceFile* output);
COSMIC_API int32_t cosmic_source_digest(const char* path,uint64_t bytes,uint8_t* result32);
COSMIC_API int32_t cosmic_inspect_bindings(const uint8_t* json,uint32_t bytes,char* meshes,uint32_t meshBytes,
                                          char* materials,uint32_t materialBytes);
COSMIC_API int32_t cosmic_source_users(CosmicRuntime* owner, uint32_t index,
                                       const uint32_t** assets, uint32_t* count);
COSMIC_API int32_t cosmic_library_warning(CosmicRuntime* owner, uint32_t index, const char** text);
COSMIC_API int32_t cosmic_origin(CosmicRuntime* owner, uint32_t kind, uint64_t id, CosmicOrigin* output);
// Begin and commit run under the project lock. Prepare uses its own
// immutable inputs on a worker. Cancel may run concurrently with prepare.
// Close the load only after all users have finished, even on failure.
COSMIC_API int32_t cosmic_load_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad** output);
COSMIC_API int32_t cosmic_load_prepare(CosmicLoad* load);
// A load can prepare one reload, one model addition or one detached
// model. The latter two return an independently owned prefab handle.
// file and stage must be absolute. The caller owns a private staging
// parent on the project's volume, including cleanup after errors. Its
// new child directory uses the final mount's basename. The recipe and
// warning views are borrowed until load close, including after commit.
COSMIC_API int32_t cosmic_model_info(CosmicRuntime* owner, uint32_t index, CosmicModelInfo* output);
COSMIC_API int32_t cosmic_model_image_light(CosmicRuntime* owner, uint32_t index, uint64_t* output);
COSMIC_API uint64_t cosmic_prefab_model_light(const CosmicPrefab* prefab);
COSMIC_API int32_t cosmic_library_image_lights(CosmicRuntime* owner, uint64_t* ids, uint32_t capacity, uint32_t* count);
COSMIC_API int32_t cosmic_load_read_model(CosmicLoad* load, uint32_t index, CosmicPrefab** assembly);
COSMIC_API int32_t cosmic_load_prepare_model(CosmicLoad* load, const CosmicModelRequest* request,
                                            CosmicModelPreview* info, CosmicPrefab** assembly);
COSMIC_API int32_t cosmic_load_model_warning(const CosmicLoad* load, uint32_t index, const char** text);
COSMIC_API int32_t cosmic_load_model_budget(const CosmicLoad* load, CosmicModelBudget* output);
// Run on a worker under the cooperating project lease, after review and
// before commit. Bind the exact old and new recipe bytes to this request.
// Recheck the staged mount and all dependencies by content. A failed
// verification invalidates any earlier successful verification.
COSMIC_API int32_t cosmic_load_verify_model(CosmicLoad* load, const uint8_t* prior, uint32_t priorBytes,
                                           const uint8_t* next, uint32_t nextBytes);
// Called synchronously under the owner lock after all checks pass.
// Publish only prepared files. Do not reenter, close handles or throw.
// Return zero after a successful recipe switch. Once called, the load
// is consumed, including when publication fails.
COSMIC_API int32_t cosmic_load_commit_model(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad* load,
                                           CosmicPublishModel publish, void* state);
COSMIC_API void cosmic_load_cancel(CosmicLoad* load);
COSMIC_API int32_t cosmic_load_commit(CosmicRuntime* owner, CosmicStamp stamp, CosmicLoad* load);
COSMIC_API void cosmic_load_close(CosmicLoad* load);
// Prepare an authored scene from bounded UTF-8 bytes outside the owner
// lock. Rules are optional only for projects without a script assembly.
// Begin and commit run under the owner lock. The old document and undo
// history are released on close. A commit starts a fresh diagnostic log.
COSMIC_API int32_t cosmic_scene_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneLoad** output);
COSMIC_API int32_t cosmic_scene_prepare(CosmicSceneLoad* load, const uint8_t* data, uint32_t size,
                                      const CosmicScriptRule* rules, uint32_t count,
                                      uint32_t validateScripts, uint32_t* objects);
COSMIC_API int32_t cosmic_scene_commit(CosmicRuntime* owner, CosmicSceneLoad* load);
COSMIC_API void cosmic_scene_close(CosmicSceneLoad* load);

// Detached scene composition. The first layer owns world settings. Reserve
// disjoint persistent ID ranges with offsets and place each layer rigidly.
// Flags 1 and 2 include secondary cameras and use host settings, respectively.
COSMIC_API int32_t cosmic_composition_begin(CosmicComposition** output);
COSMIC_API int32_t cosmic_composition_add(CosmicComposition* stack,const uint8_t* data,uint32_t size,
                                          uint64_t offset,const CosmicMatrix* placement,uint32_t flags);
COSMIC_API int32_t cosmic_composition_encode(CosmicComposition* stack,const uint8_t** data,uint32_t* size);
COSMIC_API void cosmic_composition_close(CosmicComposition* stack);

/* A level is a complete play world using the same immutable catalog.
   All sizes are bytes. Objects include dormant copies. Document and
   reserve sizes are conservative logical charges. Graph and native
   dispatch table limits track simultaneous requested allocations.
   Shared geometry and texture payload is counted once. These limits
   exclude CLR objects, solver state, worker stacks and GPU storage. */
enum {
    COSMIC_LEVEL_GAME_VIEW=1, /* A camera and representable lighting data after pooling. */
    COSMIC_LEVEL_INITIAL=2    /* Begin in edit mode, then start directly in this level. */
};
typedef struct CosmicLevelLimits {
    uint64_t inputBytes, parserBytes, documentBytes, graphBytes;
    uint64_t reserveBytes, scriptBytes, assetBytes;
    uint32_t objects, flags;
} CosmicLevelLimits;

typedef struct CosmicLevelInfo {
    uint64_t inputBytes, parserPeak, documentBytes, graphBytes, graphPeak;
    uint64_t reserveBytes, indexBytes, scriptPeak, assetBytes;
    uint32_t authored, objects, bodies, instances;
} CosmicLevelInfo;

COSMIC_API int32_t cosmic_require_game_view(CosmicRuntime* owner, CosmicStamp stamp);

/* Begin while playing, or use INITIAL to prepare a first world directly
   from the exact edit revision. The initial world never calls the edit
   document's scripts. A rejected initial startup leaves all edit tokens
   valid, and a successful start invalidates competing preparations.
   Prepare once on a worker with no runtime
   references, user callbacks or retained input pointers. Cancel may
   overlap preparation. Serialize all other operations per handle.
   Null limits select defaults. Ticks may elapse before activation.
   Pass the current stamp to activate on the owner thread. A successful
   activation starts at tick zero with a fresh generation and keeps the
   original edit history for Stop. A failed startup leaves the previous
   world running. Previous shutdown errors are reported separately after
   a successful start. Release the handle after either outcome, preferably
   off-thread, to reclaim the uninstalled world's storage. */
COSMIC_API int32_t cosmic_level_begin(CosmicRuntime* owner, CosmicStamp stamp, const CosmicLevelLimits* limits,
                                     CosmicLevel** output);
/* info is cleared on any failure, including a canceled or consumed handle. */
COSMIC_API int32_t cosmic_level_prepare(CosmicLevel* load, const uint8_t* data, uint32_t size,
                                       const CosmicScriptRule* rules, uint32_t count,
                                       const CosmicPoolRule* pools, uint32_t poolCount, CosmicLevelInfo* info);
/* Valid after successful preparation. Read on the loading thread.
   As with prepare(), only cancellation may race this call. */
COSMIC_API int32_t cosmic_level_inputs(CosmicLevel* load, CosmicLevelInputs* view);
COSMIC_API void cosmic_level_cancel(CosmicLevel* load);
COSMIC_API int32_t cosmic_level_activate(CosmicRuntime* owner, CosmicStamp stamp, CosmicLevel* load,
                                        CosmicDispatch dispatch, void* context, uint32_t* previousFailed);
COSMIC_API void cosmic_level_close(CosmicLevel* load);

// Begin and page are short owner calls. Capture the authored document
// even during play. Encode off-thread after the final page. The UTF-8
// buffer is borrowed until close. Serialize calls to each copy.
COSMIC_API int32_t cosmic_copy_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneCopy** output);
COSMIC_API int32_t cosmic_copy_page(CosmicRuntime* owner, CosmicSceneCopy* copy, uint32_t* done);
COSMIC_API int32_t cosmic_copy_encode(CosmicSceneCopy* copy, const uint8_t** data, uint32_t* size);
COSMIC_API void cosmic_copy_close(CosmicSceneCopy* copy);

// A game export pairs the paged document with the exact installed assets.
// Begin only while stopped, then use copy_page, copy_encode, copy_assets
// and copy_close. Cancellation is the only concurrent call on this handle.
// As with snapshot, publish the entire staging directory only on success.
COSMIC_API int32_t cosmic_export_begin(CosmicRuntime* owner, CosmicStamp stamp, CosmicSceneCopy** output);
COSMIC_API int32_t cosmic_copy_assets(CosmicSceneCopy* copy, const char* assets);
COSMIC_API int32_t cosmic_copy_character(CosmicSceneCopy* copy,const char* assets,const char* motion);
// The staged game scene and numbered siblings must already be complete.
// Writes a standard pack and the corresponding level index in one folder.
COSMIC_API int32_t cosmic_copy_indexed(CosmicSceneCopy* copy, const char* assets, const uint32_t* ids,
                                      uint32_t count);
// Estimate one game against the frozen library without writing any files.
// Page the live copy first. Supply Start, then each registered scene once.
// Null data and zero length select the frozen live scene at its actual
// position. Costs are bytes and ordinals are zero based. Only cancellation
// can overlap a call on the same handle.
typedef struct CosmicStreamCosts {
    uint64_t entry, largest, upload, overlap, together, combinedUpload;
    uint32_t levels, first, second, uploadLevel;
} CosmicStreamCosts;
COSMIC_API int32_t cosmic_copy_measure(CosmicSceneCopy* copy, const uint8_t* data, uint32_t size);
COSMIC_API int32_t cosmic_copy_costs(CosmicSceneCopy* copy, CosmicStreamCosts* output);
COSMIC_API int32_t cosmic_copy_route_costs(CosmicSceneCopy* copy, const uint8_t* routes, uint32_t length,
                                            CosmicStreamCosts* output);
COSMIC_API void cosmic_copy_cancel(CosmicSceneCopy* copy);

// Freeze the current world and retain its displayed resources. File I/O
// can proceed independently after releasing the session lock.
COSMIC_API int32_t cosmic_freeze(CosmicRuntime* owner, CosmicStamp stamp, CosmicSnapshot** output);
// Equality is meaningful only within one runtime. The asset generation
// advances on installation, Play preview and restoration. The document
// digest describes only the serialized scene.
typedef struct CosmicSnapshotKey {
    uint64_t assets;
    uint8_t document[32];
} CosmicSnapshotKey;
COSMIC_API int32_t cosmic_snapshot_key(const CosmicSnapshot* snapshot, CosmicSnapshotKey* output);
COSMIC_API int32_t cosmic_write_snapshot(CosmicSnapshot* snapshot, const char* scene, const char* assets);
COSMIC_API void cosmic_snapshot_close(CosmicSnapshot* snapshot);
// Stage two distinct new files in caller-owned scratch storage. The
// caller discards the whole staging directory on success or failure.
COSMIC_API int32_t cosmic_snapshot(CosmicRuntime* owner, CosmicStamp stamp, const char* scene, const char* catalog);
// An ID of zero selects by ordinal. Embedded pointers are borrowed until
// the next mutation. The managed host immediately copies these values.
/* Absolute index in the current play's spawn table, including descendants.
   Ordinary objects return UINT32_MAX. A missing object, stale stamp or
   stopped session fails without touching the result. */
COSMIC_API int32_t cosmic_spawn_index(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint32_t* index);
COSMIC_API int32_t cosmic_object(CosmicRuntime* owner, uint64_t id, uint32_t slot, CosmicObject* output);
COSMIC_API int32_t cosmic_object_v2(CosmicRuntime*, uint64_t id, uint32_t slot, CosmicObject*,
                                    CosmicLightProfile*, CosmicCameraProfile*);
COSMIC_API int32_t cosmic_object_v3(CosmicRuntime*, uint64_t id, uint32_t slot, CosmicObject*,
                                    CosmicLightProfile*, CosmicCameraProfile*, CosmicParticleState*, uint32_t bytes);
COSMIC_API int32_t cosmic_components_v2(CosmicRuntime*, CosmicStamp, uint64_t id, const CosmicComponents*,
                                        const CosmicLightProfile*, const CosmicCameraProfile*);
// The optional profile belongs to the same snapshot as the object.
// The light flag on the object distinguishes an absent lamp from a point.
COSMIC_API int32_t cosmic_object_profiled(CosmicRuntime* owner, uint64_t id, uint32_t slot,
                                          CosmicObject* output, CosmicLightProfile* profile);
// Measure a library assembly with an identity root, or an individual
// imported mesh. Pass exactly one of model and mesh. Includes rest skinning.
COSMIC_API int32_t cosmic_model_bounds(CosmicRuntime*,CosmicStamp,const CosmicPrefab* model,
                                       uint64_t mesh,CosmicBounds* output);
// Read current mesh bounds in a rigid coordinate frame (NULL for
// world axes). Set descendants to 1 to include the object's children.
// A successful query with no geometry has meshes == 0.
COSMIC_API int32_t cosmic_bounds(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint32_t descendants,
                                 const CosmicMatrix* frame, CosmicBounds* output);
// Sample an authored clip on a private pose. UINT32_MAX and time zero
// requests the rest pose. These operations do not change playback state.
COSMIC_API int32_t cosmic_sample_bounds(CosmicRuntime*,CosmicStamp,uint64_t id,uint32_t descendants,
                                        const CosmicMatrix* frame,uint32_t clip,double seconds,CosmicBounds* output);
COSMIC_API int32_t cosmic_collision_geometry(CosmicRuntime*,CosmicStamp,uint64_t id,uint32_t descendants,
                                             const CosmicMatrix* frame,uint32_t clip,double seconds,
                                             CosmicCollisionStream* output);
// Fields in ascending ID order for one attached script. At most 64
// records. Text remains borrowed only until the next scene mutation.
COSMIC_API int32_t cosmic_get_fields(CosmicRuntime* owner, uint64_t id, uint64_t script, CosmicField* output,
                                     uint32_t capacity, uint32_t* written);
COSMIC_API int32_t cosmic_set_fields(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint64_t script,
                                     const CosmicField* fields, uint32_t count);
COSMIC_API int32_t cosmic_set_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldEdit* edits,
                                          uint32_t count);
// Borrow values and reset IDs for one call. Apply 1..262144 patches as a
// single edit. Per (object, script), name 1..64 distinct nonzero IDs once.
// Resetting an absent ID is a no-op. Unnamed values survive unchanged.
COSMIC_API int32_t cosmic_patch_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldPatch* patches,
                                            uint32_t count);
COSMIC_API int32_t cosmic_save_new(CosmicRuntime* owner, CosmicStamp stamp, const char* path);
COSMIC_API int32_t cosmic_create(CosmicRuntime* owner, CosmicStamp stamp, uint64_t parent, const char* name);
COSMIC_API int32_t cosmic_rename(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const char* name);
COSMIC_API int32_t cosmic_create_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                                      uint32_t count, uint64_t* firstId);
// A non-null profiles array has count entries, one per object in input
// order. Entries for objects without a lamp must be zero.
// Both profile arrays, when present, have count entries. For restoration
// supply the historical IDs instead of an output for the first new ID.
COSMIC_API int32_t cosmic_write_objects(CosmicRuntime*, CosmicStamp, const CosmicCreation*, uint32_t count,
                                        const CosmicLightProfile*, const CosmicCameraProfile*,
                                        uint64_t* firstId, const uint64_t* restored);
// The optional particle arrays are sparse. Supply one state per listed
// object index, ordered strictly by index. The stride checks the state ABI.
COSMIC_API int32_t cosmic_write_objects_v2(CosmicRuntime*, CosmicStamp, const CosmicCreation*, uint32_t count,
                                           const CosmicLightProfile*, const CosmicCameraProfile*,
                                           const uint32_t* particleRows, const CosmicParticleState* particles,
                                           uint32_t particleCount, uint32_t stride,
                                           uint64_t* firstId, const uint64_t* restored);
// Additional placement data is accepted only when restoring known IDs.
COSMIC_API int32_t cosmic_write_objects_v3(CosmicRuntime*, CosmicStamp, const CosmicCreation*, uint32_t count,
                                           const CosmicLightProfile*, const CosmicCameraProfile*,
                                           const uint32_t* particleRows, const CosmicParticleState* particles,
                                           uint32_t particleCount, uint32_t stride,
                                           uint64_t* firstId, const uint64_t* restored,
                                           const uint8_t* placementData, uint32_t placementBytes);
COSMIC_API int32_t cosmic_create_batch_profiled(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                                               uint32_t count, const CosmicLightProfile* profiles, uint64_t* firstId);
// Reattach a deleted mesh, preserving the remaining components on this row.
COSMIC_API int32_t cosmic_restore_mesh(CosmicRuntime*,CosmicStamp,uint64_t id,const CosmicComponents* mesh,
                                       const uint8_t* placementData,uint32_t placementBytes);
// Compare precision and emission after matching the public profile.
COSMIC_API int32_t cosmic_matches_light_details(CosmicRuntime*,CosmicStamp,uint64_t id,
                                                const uint8_t* placementData,uint32_t placementBytes,
                                                uint32_t* matches);
// Restore only the light, including precision and emission beyond the public profile.
COSMIC_API int32_t cosmic_restore_light(CosmicRuntime*,CosmicStamp,uint64_t id,const CosmicComponents* lamp,
                                        const CosmicLightProfile* profile,const uint8_t* placementData,
                                        uint32_t placementBytes);
// Explicit recovery of missing members from the current document's placement
// record. Existing IDs and draft references are rejected.
COSMIC_API int32_t cosmic_restore_objects(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                                         uint32_t count, const CosmicLightProfile* profiles, const uint64_t* ids);
// Capture, decode and encode return a new owner on success. A prefab
// survives scene replacement and project close. Encoding is independent
// of the asset and owns its UTF-8 text until cosmic_prefab_encoding_close.
COSMIC_API int32_t cosmic_prefab_capture(CosmicRuntime* owner, CosmicStamp stamp, uint64_t root,
                                        const uint8_t project[16], const uint8_t id[16],
                                        const char* name, uint32_t nameBytes, CosmicPrefab** output);
COSMIC_API int32_t cosmic_prefab_decode(const uint8_t* file, uint32_t bytes, CosmicPrefab** output);
COSMIC_API const CosmicPrefabInfo* cosmic_prefab_info(const CosmicPrefab* prefab);
COSMIC_API int32_t cosmic_prefab_placement_data(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                                               const uint8_t** text, uint32_t* bytes);
COSMIC_API int32_t cosmic_prefab_encode(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                                       const uint8_t** text, uint32_t* bytes);
COSMIC_API void cosmic_prefab_encoding_close(CosmicPrefabEncoding* encoding);
COSMIC_API void cosmic_prefab_close(CosmicPrefab* prefab);

/* Cross-project retargeting requires explicit mappings for every mesh,
   material, script, sound and transform track (kind 5) referenced by
   the source, including identity mappings. */
typedef struct CosmicPrefabAsset {
    uint64_t source,target;
    uint32_t kind,reserved;
} CosmicPrefabAsset;
typedef struct CosmicPrefabAssetField {
    uint64_t script;
    uint32_t field,kind;
} CosmicPrefabAssetField;
typedef struct CosmicPrefabConflict {
    uint64_t root,object,script;
    uint32_t field,property;
} CosmicPrefabConflict;
typedef struct CosmicPrefabChanges {
    uint32_t objects,conflicts,applied;
} CosmicPrefabChanges;
COSMIC_API int32_t cosmic_prefab_remap(CosmicRuntime* owner,CosmicStamp stamp,
    const CosmicPrefab* source,const uint8_t project[16],const uint8_t id[16],
    const CosmicPrefabAsset* maps,uint32_t count,const CosmicPrefabAssetField* fields,uint32_t typed,
    const CosmicScriptRule* rules,uint32_t ruleCount,CosmicPrefab** result);
/* Policy: 0 preview, 1 abort on conflict, 2 preserve local, 3 use source.
   Supplying zero conflict storage still reports the complete count. */
COSMIC_API int32_t cosmic_prefab_update(CosmicRuntime* owner,CosmicStamp stamp,const uint8_t project[16],
    const CosmicPrefab* before,const CosmicPrefab* after,const uint64_t* roots,uint32_t count,
    const uint64_t* targets,uint32_t targetCount,uint32_t policy,const CosmicScriptRule* rules,uint32_t ruleCount,
    CosmicPrefabConflict* conflicts,uint32_t capacity,CosmicPrefabChanges* result);
// Borrow inputs for the duration of this call. Targets are persistent
// scene IDs in placement order, then by input index. All scripts must
// have current rules. Each root ID is first + index * stride.
COSMIC_API int32_t cosmic_instantiate(CosmicRuntime* owner, CosmicStamp stamp, const uint8_t project[16],
                                     const CosmicPrefab* prefab, const CosmicPrefabPlacement* placements,
                                     uint32_t count, const uint64_t* targets, uint32_t targetCount,
                                     const CosmicScriptRule* rules, uint32_t ruleCount, CosmicInstances* result);
// Reparent one or more disjoint branches under a new selected scene
// root. The current scene must contain all branches and have a free slot.
// Its pivot is a world matrix. NULL uses the first member's world origin
// and identity axes. A non-NULL body must be valid at that pivot.
// Output is written only on success. All inputs are borrowed for this call.
COSMIC_API int32_t cosmic_group(CosmicRuntime* owner, CosmicStamp stamp, const char* name,
                               const uint64_t* members, uint32_t count, const CosmicMatrix* pivot,
                               const CosmicRigidBody* body, uint64_t* rootId);
// NULL for a pose compatible with a body. Otherwise a static UTF-8 message.
// This pure check neither accesses a runtime nor changes its last error.
COSMIC_API const char* cosmic_body_root_issue(uint64_t parent, const CosmicMatrix* local);
COSMIC_API int32_t cosmic_duplicate(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id);
COSMIC_API int32_t cosmic_read_particles(CosmicRuntime*,CosmicStamp,uint64_t id,CosmicParticleState*,uint32_t bytes);
COSMIC_API int32_t cosmic_set_particles(CosmicRuntime*,CosmicStamp,uint64_t id,const CosmicParticleState*,uint32_t bytes);
COSMIC_API int32_t cosmic_check_particles(CosmicRuntime*,CosmicStamp,uint64_t id,const CosmicParticleState*,uint32_t bytes,
                                          uint32_t* total);
// Motion settings use the mesh.motion scene schema. A null destination
// requests the exact byte count. Zero bytes clears authored motion.
COSMIC_API int32_t cosmic_read_mesh_motion(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                           uint8_t* json, uint32_t capacity, uint32_t* bytes);
COSMIC_API int32_t cosmic_set_mesh_motion(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                          const uint8_t* json, uint32_t bytes);
COSMIC_API int32_t cosmic_components(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                     const CosmicComponents* components);
// The optional profile replaces the angular and motion settings atomically
// with the other components. NULL retains the prior settings on an edit.
COSMIC_API int32_t cosmic_components_profiled(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                              const CosmicComponents* components, const CosmicLightProfile* profile);
// Editing ordinary components preserves an existing light's angular
// profile. A profile edit requires a light unless create is explicitly set.
COSMIC_API int32_t cosmic_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                        CosmicLightProfile* output);
COSMIC_API int32_t cosmic_set_light_profile(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                            const CosmicLightProfile* profile, uint32_t create);
// The getter returns defaults when absent and sets present to zero.
// A NULL setting removes scene ownership. Edits participate in undo.
COSMIC_API int32_t cosmic_scene_physics(CosmicRuntime* owner, CosmicStamp stamp,
                                        CosmicScenePhysics* output, uint32_t* present);
COSMIC_API int32_t cosmic_set_scene_physics(CosmicRuntime* owner, CosmicStamp stamp,
                                            const CosmicScenePhysics* settings);
// The getter supplies legacy defaults and present=0 for unauthored scenes.
// Pass NULL to clear the block in one undoable edit.
COSMIC_API int32_t cosmic_scene_environment_v2(CosmicRuntime* owner, CosmicStamp stamp,
                                               CosmicSceneEnvironment* output, uint32_t* present, uint32_t bytes);
COSMIC_API int32_t cosmic_set_scene_environment_v2(CosmicRuntime* owner, CosmicStamp stamp,
                                                   const CosmicSceneEnvironment* settings, uint32_t bytes);
// Replace or remove each addressed body as one undoable edit.
COSMIC_API int32_t cosmic_set_bodies(CosmicRuntime* owner, CosmicStamp stamp,
                                     const CosmicBodyEdit* items, uint32_t count);
// Commit a complete transform transaction with a single revision check.
COSMIC_API int32_t cosmic_transforms(CosmicRuntime* owner, CosmicStamp stamp,
                                     const CosmicTransform* items, uint32_t count);
// Apply all transforms, visual components and the optional environment as
// one undoable edit. changeEnvironment=0 leaves the environment unchanged.
// With changeEnvironment=1 a null settings pointer restores the defaults.
COSMIC_API int32_t cosmic_visual_batch_v2(CosmicRuntime*, CosmicStamp, const CosmicTransform*, uint32_t poseCount,
                                          const CosmicVisualEdit*, uint32_t partCount, const CosmicSceneEnvironment*,
                                          uint32_t bytes, uint32_t changeEnvironment, const CosmicCameraProfile*);
COSMIC_API int32_t cosmic_visual_batch(CosmicRuntime* owner, CosmicStamp stamp,
                                       const CosmicTransform* poses, uint32_t poseCount,
                                       const CosmicVisualEdit* parts, uint32_t partCount,
                                       const CosmicSceneEnvironment* settings, uint32_t bytes, uint32_t changeEnvironment);
COSMIC_API int32_t cosmic_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                  const uint64_t* scripts, uint32_t count);
COSMIC_API int32_t cosmic_replace_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                         const uint64_t* scripts, uint32_t count,
                                         const CosmicField* fields, uint32_t fieldCount);
COSMIC_API int32_t cosmic_select(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id);
COSMIC_API int32_t cosmic_erase(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id);
// Retained payload bytes, configured ceilings and remaining contiguous
// actions. Mode 0 reads, 1 previews, 2 requires lossless reconfiguration,
// 3 authorizes dropping distant edits. Modes 1-3 require the current stamp.
typedef struct CosmicHistory {
    uint64_t bytes, byteLimit;
    uint32_t undo, redo, actionLimit, reserved;
} CosmicHistory;
COSMIC_API int32_t cosmic_history(CosmicRuntime* owner, CosmicStamp stamp, uint32_t mode,
                                  uint32_t actions, uint64_t bytes, uint32_t size, CosmicHistory* output);
COSMIC_API int32_t cosmic_undo(CosmicRuntime* owner, CosmicStamp stamp);
COSMIC_API int32_t cosmic_redo(CosmicRuntime* owner, CosmicStamp stamp);
// The host owns the callback and context through stop. One call for the
// complete list of script components per phase, regardless of entity count.
COSMIC_API int32_t cosmic_play(CosmicRuntime* owner, CosmicStamp stamp, CosmicDispatch dispatch, void* context);
/* Rules are sorted and unique. Zero rules and a null pointer are
   equivalent to cosmic_play. No callback runs if preparing copies fails. */
COSMIC_API int32_t cosmic_play_pooled(CosmicRuntime* owner, CosmicStamp stamp, CosmicDispatch dispatch,
                                       void* context, const CosmicPoolRule* rules, uint32_t count);
COSMIC_API int32_t cosmic_advance(CosmicRuntime* owner, CosmicStamp stamp, uint32_t ticks, CosmicInput input);
// Hold the action levels for all ticks. Each pulse adds both edges on
// the first tick only. Calling cosmic_advance supplies two zero masks.
COSMIC_API int32_t cosmic_advance_actions(CosmicRuntime* owner, CosmicStamp stamp, uint32_t ticks,
                                          CosmicInput input, uint64_t held, uint64_t pulses);
// Supply 1..65536 consecutive fixed updates. Samples must remain immutable
// until the call returns, including during callbacks. All axes are checked
// before the first update. Each sample has its own pulse mask.
COSMIC_API int32_t cosmic_advance_samples(CosmicRuntime* owner, CosmicStamp stamp,
                                          const CosmicTickInput* samples, uint32_t ticks);
COSMIC_API int32_t cosmic_stop(CosmicRuntime* owner, CosmicStamp stamp);

#ifdef __cplusplus
}
#endif
