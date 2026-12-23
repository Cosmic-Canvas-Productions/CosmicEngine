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
// CosmicComponents layout. Both zero selects an omnidirectional lamp.
typedef struct CosmicLightProfile {
    float innerRadians, outerRadians;
    uint32_t moving;
} CosmicLightProfile;
typedef struct CosmicObject {
    uint64_t id, parent;
    CosmicComponents components;
    uint32_t scriptCount, hidden; /* COSMIC_HIDDEN_SELF | COSMIC_HIDDEN_ANCESTOR */
    CosmicMatrix local, world;
    const char* name;
    const uint64_t* scripts;
    const CosmicRigidBody* body; /* optional, borrowed like the name */
} CosmicObject;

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

// Zero denotes success. Copy the thread-local error string immediately.
COSMIC_API uint32_t cosmic_version(void);
// Additional phase-0 flags supported by this host. Treat a missing
// export on older v50 hosts as zero. The v50 call layout is unchanged.
COSMIC_API uint32_t cosmic_script_options(void);
COSMIC_API const char* cosmic_error(void);
COSMIC_API int32_t cosmic_open(const char* path, const char* catalog, uint32_t workerLimit, CosmicRuntime** output);
COSMIC_API int32_t cosmic_open_library(const char* path, const char* library, uint32_t workerLimit, CosmicRuntime** output);
// A complete character owns one immutable pack and the matching motion.
typedef struct CosmicCharacterInfo {
    uint64_t mesh, motionBytes, solverBytes;
    uint32_t nodes, joints, clips, slots;
} CosmicCharacterInfo;
typedef struct CosmicCharacterClip {
    const char* name;
    double seconds;
    uint32_t tracks, reserved;
} CosmicCharacterClip;
COSMIC_API int32_t cosmic_open_character(const char* scene, const char* model, const char* motion,
                                        uint64_t motionLimit, uint32_t workers, uint32_t slots, CosmicRuntime** output);
COSMIC_API int32_t cosmic_character_info(CosmicRuntime*, CosmicCharacterInfo*);
COSMIC_API int32_t cosmic_character_clip(CosmicRuntime*, uint32_t index, CosmicCharacterClip*);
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
COSMIC_API int32_t cosmic_asset_users(CosmicRuntime* owner, uint32_t kind, uint64_t id, uint32_t offset,
                                      uint64_t* items, uint32_t capacity, uint32_t* written, uint32_t* next);
COSMIC_API int32_t cosmic_reload_assets(CosmicRuntime* owner, CosmicStamp stamp);
COSMIC_API int32_t cosmic_refresh_scripts(CosmicRuntime* owner, CosmicStamp stamp,
                                         const CosmicScriptRule* rules, uint32_t count);
/* Last successful script refresh or document load, including transformed
   undo records. Counts persist until the next successful refresh/load. */
COSMIC_API int32_t cosmic_script_migration(CosmicRuntime* owner, CosmicScriptMigration* output);
COSMIC_API int32_t cosmic_library_info(CosmicRuntime* owner, CosmicLibraryInfo* output);
COSMIC_API int32_t cosmic_source_file(CosmicRuntime* owner, uint32_t index, CosmicSourceFile* output);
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
COSMIC_API int32_t cosmic_load_read_model(CosmicLoad* load, uint32_t index, CosmicPrefab** assembly);
COSMIC_API int32_t cosmic_load_prepare_model(CosmicLoad* load, const CosmicModelRequest* request,
                                            CosmicModelPreview* info, CosmicPrefab** assembly);
COSMIC_API int32_t cosmic_load_model_warning(const CosmicLoad* load, uint32_t index, const char** text);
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

/* A level is a complete play world using the same immutable catalog.
   All sizes are bytes. Objects include dormant copies. Document and
   reserve sizes are conservative logical charges. Graph and native
   dispatch table limits track simultaneous requested allocations.
   Shared geometry and texture payload is counted once. These limits
   exclude CLR objects, solver state, worker stacks and GPU storage. */
enum {
    COSMIC_LEVEL_GAME_VIEW=1, /* A camera and at most 64 local lights after pooling. */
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
COSMIC_API void cosmic_copy_cancel(CosmicSceneCopy* copy);

// Freeze the current world and retain its accepted resources. File I/O
// can proceed independently after releasing the session lock.
COSMIC_API int32_t cosmic_freeze(CosmicRuntime* owner, CosmicStamp stamp, CosmicSnapshot** output);
// Equality is meaningful only within one runtime. Each successful asset
// installation changes the key, even if the source manifest is unchanged.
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
// Read current mesh bounds in a rigid coordinate frame (NULL for
// world axes). Set descendants to 1 to include the object's children.
// A successful query with no geometry has meshes == 0.
COSMIC_API int32_t cosmic_bounds(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint32_t descendants,
                                 const CosmicMatrix* frame, CosmicBounds* output);
// Fields in ascending ID order for one attached script. At most 64
// records. Text remains borrowed only until the next scene mutation.
COSMIC_API int32_t cosmic_get_fields(CosmicRuntime* owner, uint64_t id, uint64_t script, CosmicField* output,
                                     uint32_t capacity, uint32_t* written);
COSMIC_API int32_t cosmic_set_fields(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, uint64_t script,
                                     const CosmicField* fields, uint32_t count);
COSMIC_API int32_t cosmic_set_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldEdit* edits,
                                          uint32_t count);
// Borrow values and reset IDs for one call. Apply 1..1024 patches as a
// single edit. Per (object, script), name 1..64 distinct nonzero IDs once.
// Resetting an absent ID is a no-op. Unnamed values survive unchanged.
COSMIC_API int32_t cosmic_patch_fields_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicFieldPatch* patches,
                                            uint32_t count);
COSMIC_API int32_t cosmic_save_new(CosmicRuntime* owner, CosmicStamp stamp, const char* path);
COSMIC_API int32_t cosmic_create(CosmicRuntime* owner, CosmicStamp stamp, uint64_t parent, const char* name);
COSMIC_API int32_t cosmic_rename(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id, const char* name);
COSMIC_API int32_t cosmic_create_batch(CosmicRuntime* owner, CosmicStamp stamp, const CosmicCreation* items,
                                      uint32_t count, uint64_t* firstId);
// Capture, decode and encode return a new owner on success. A prefab
// survives scene replacement and project close. Encoding is independent
// of the asset and owns its UTF-8 text until cosmic_prefab_encoding_close.
COSMIC_API int32_t cosmic_prefab_capture(CosmicRuntime* owner, CosmicStamp stamp, uint64_t root,
                                        const uint8_t project[16], const uint8_t id[16],
                                        const char* name, uint32_t nameBytes, CosmicPrefab** output);
COSMIC_API int32_t cosmic_prefab_decode(const uint8_t* file, uint32_t bytes, CosmicPrefab** output);
COSMIC_API const CosmicPrefabInfo* cosmic_prefab_info(const CosmicPrefab* prefab);
COSMIC_API int32_t cosmic_prefab_encode(const CosmicPrefab* prefab, CosmicPrefabEncoding** encoding,
                                       const uint8_t** text, uint32_t* bytes);
COSMIC_API void cosmic_prefab_encoding_close(CosmicPrefabEncoding* encoding);
COSMIC_API void cosmic_prefab_close(CosmicPrefab* prefab);
// Borrow inputs for the duration of this call. Targets are persistent
// scene IDs in placement order, then by input index. All scripts must
// have current rules. Each root ID is first + index * stride.
COSMIC_API int32_t cosmic_instantiate(CosmicRuntime* owner, CosmicStamp stamp, const uint8_t project[16],
                                     const CosmicPrefab* prefab, const CosmicPrefabPlacement* placements,
                                     uint32_t count, const uint64_t* targets, uint32_t targetCount,
                                     const CosmicScriptRule* rules, uint32_t ruleCount, CosmicInstances* result);
// Reparent 1..1024 disjoint branches under a new selected scene root.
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
COSMIC_API int32_t cosmic_components(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                     const CosmicComponents* components);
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
COSMIC_API int32_t cosmic_scripts(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id,
                                  const uint64_t* scripts, uint32_t count);
COSMIC_API int32_t cosmic_select(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id);
COSMIC_API int32_t cosmic_erase(CosmicRuntime* owner, CosmicStamp stamp, uint64_t id);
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
