#pragma once

#include <Interop/Runtime.h>

#ifdef __cplusplus
extern "C" {
#endif

// Studio adds these entry points to its private copy of CosmicNative.
// All operations on a view, including disposal, run on one render thread.
// Only sync accesses the project. Build and draw take no project lock.
typedef struct CosmicViewport CosmicViewport;
typedef struct CosmicViewSource CosmicViewSource;
// Immutable accepted data for worker-side thumbnails. Release through
// cosmic_view_release even when the editor has switched projects.
COSMIC_API int32_t cosmic_studio_assets(CosmicRuntime*, CosmicViewSource**);
typedef struct CosmicStudioBone {
    float x,y,z;
    uint32_t parent;
    const char* name;
    uint32_t bytes, joint;
} CosmicStudioBone;
// Reuses private solver storage. Copy names before releasing the source.
COSMIC_API int32_t cosmic_studio_pose(CosmicViewSource*,const void* frame,CosmicStudioBone*,uint32_t nodes);
COSMIC_API int32_t cosmic_studio_thumbnail(const CosmicViewSource*, uint64_t mesh, uint64_t material,
    uint32_t side, float yaw, float pitch, uint32_t* bgra, uint32_t count);
COSMIC_API int32_t cosmic_studio_surface(const CosmicViewSource*, uint64_t mesh, uint32_t side,
    float yaw, float pitch, uint32_t* bgra, uint32_t count, const uint8_t* color, const uint8_t* surface,
    uint32_t bytes, uint32_t textureSide, float cutoff);
COSMIC_API int32_t cosmic_studio_read_surface(const CosmicViewSource*, uint64_t material,
    uint8_t* color, uint8_t* surface, uint32_t bytes, float* cutoff);
// Optical parameters are separate from baked maps and alpha coverage.
// Read with null color and surface and zero bytes for metadata only.
typedef struct CosmicSurfaceProfile {
    uint32_t model; // 0 solid, 1 glass, 2 textile, 3 foliage, 4 emitter
    float weight, ior, opticalDepth;
} CosmicSurfaceProfile;
COSMIC_API int32_t cosmic_studio_surface_v2(const CosmicViewSource*, uint64_t mesh, uint32_t side,
    float yaw, float pitch, uint32_t* bgra, uint32_t count, const uint8_t* color, const uint8_t* surface,
    uint32_t bytes, uint32_t textureSide, float cutoff, const CosmicSurfaceProfile*, uint32_t profileBytes);
COSMIC_API int32_t cosmic_studio_read_surface_v2(const CosmicViewSource*, uint64_t material,
    uint8_t* color, uint8_t* surface, uint32_t bytes, float* cutoff, CosmicSurfaceProfile*, uint32_t profileBytes);
COSMIC_API int32_t cosmic_studio_material_check(const uint32_t* code,uint32_t words,uint32_t side,
    const float* inputs,uint32_t inputCount,float* results,uint32_t outputCount,uint32_t validation);
COSMIC_API int32_t cosmic_studio_prepare_revision(CosmicLoad*, const uint8_t* prior, uint32_t priorBytes,
    const uint8_t* recipe, uint32_t recipeBytes, uint8_t* digest);
COSMIC_API int32_t cosmic_studio_verify_revision(CosmicLoad*);
typedef struct CosmicViewCamera {
    float x,y,z, targetX,targetY,targetZ, upX,upY,upZ, fov;
} CosmicViewCamera;
enum { COSMIC_VIEW_ORBIT = 1, COSMIC_VIEW_PICK = 2, COSMIC_VIEW_CUT = 4, COSMIC_VIEW_SNAPSHOT = 8,
       COSMIC_VIEW_SETTLE_LIGHTING = 16, COSMIC_VIEW_REFERENCE = 32,
       COSMIC_VIEW_SUN_ONLY = 64, COSMIC_VIEW_SKY_ONLY = 128, COSMIC_VIEW_LOCAL_ONLY = 192,
       COSMIC_VIEW_LIGHT_MASK = 192, COSMIC_VIEW_ORTHOGRAPHIC = 256 };
typedef struct CosmicViewRequest {
    uint32_t width, height, flags, samples;
    CosmicViewCamera orbit;
    float u,v;
} CosmicViewRequest;
typedef struct CosmicViewFrame {
    CosmicStamp stamp;
    uint64_t picked;
    uint32_t hasCamera, errors;
    CosmicViewCamera camera;
} CosmicViewFrame;
enum { COSMIC_VIEW_VALIDATE = 1, COSMIC_VIEW_RASTER = 2, COSMIC_VIEW_QUALITY_SHIFT = 2,
       COSMIC_VIEW_PREFER_VOLUME = 16, COSMIC_VIEW_DIAGNOSTIC_SHIFT = 8,
       COSMIC_VIEW_TIMINGS = 65536, COSMIC_VIEW_SCALE_SHIFT = 17 };
typedef struct CosmicViewStats {
    uint64_t submission, allocated, transientBytes;
    double gpuMs, fenceMs, captureMs;
    uint32_t uploadCount, pickDraws, skinnedVertices, viewPhase;
} CosmicViewStats;
COSMIC_API int32_t cosmic_view_stats(CosmicViewport*, CosmicViewStats*);
enum { COSMIC_LIGHT_RASTER_SKY, COSMIC_LIGHT_RASTER_VOXELS, COSMIC_LIGHT_RAY_SKY,
       COSMIC_LIGHT_RAY_CACHE, COSMIC_LIGHT_DIAGNOSTIC, COSMIC_LIGHT_RAY_VOXELS, COSMIC_LIGHT_REFERENCE };
typedef struct CosmicGpuTimes {
    double geometryMs, captureMs, bounceMs, gatherMs, shadingMs, filterMs, atmosphereMs, lensMs, otherMs;
} CosmicGpuTimes;
typedef struct CosmicViewProfile {
    CosmicViewStats stats;
    uint32_t rasterWidth, rasterHeight, lightingMode, timestamps;
    CosmicGpuTimes passes;
    // CPU setup through submission (excluding the slot fence), then
    // invalidation and pixel transfer within stats.captureMs.
    double preparationMs, displayCopyMs;
} CosmicViewProfile;
COSMIC_API int32_t cosmic_view_profile(CosmicViewport*, CosmicViewProfile*, uint32_t bytes);
// The last successfully drawn frame. EV100 and target precede compensation.
typedef struct CosmicViewExposure {
    float ev100, targetEV, compensation;
    uint32_t automatic;
} CosmicViewExposure;
COSMIC_API int32_t cosmic_view_exposure(CosmicViewport*, CosmicViewExposure*, uint32_t bytes);
typedef struct CosmicViewReadings {
    CosmicViewExposure exposure;
    uint32_t canPathTrace, pathSamples;
} CosmicViewReadings;
COSMIC_API int32_t cosmic_view_save_reference(CosmicViewport*, const char* filename, uint32_t samples);
COSMIC_API int32_t cosmic_view_readings(CosmicViewport*, CosmicViewReadings*, uint32_t bytes);
COSMIC_API int32_t cosmic_view_timings(CosmicViewport*, uint32_t enabled);
// Unit-luminance linear Rec.709 tint for the editor's light swatches.
// This CPU conversion is shared with the renderer and needs no viewport.
COSMIC_API int32_t cosmic_view_blackbody(float kelvin, float rgb[3]);
// Quality preset in bits 0..15 and optional scale in 1/30000 units in bits 16..31.
COSMIC_API int32_t cosmic_view_quality(CosmicViewport*, uint32_t quality, uint32_t* applied);
typedef struct CosmicCanvasStats {
    double prepareMs, gpuMs, coveredPixels;
    uint64_t hits, misses, evictions;
    uint32_t cachedBytes, entries, instances, quadBytes, maskBytes, reservedBytes;
} CosmicCanvasStats;
COSMIC_API int32_t cosmic_view_canvas_stats(CosmicViewport*, CosmicCanvasStats*, uint32_t bytes);
typedef struct CosmicViewPoint {
    float x,y,z,depth;
    float vertexX,vertexY,vertexZ;
    uint32_t hasVertex,materialSlot;
} CosmicViewPoint;
// Query on the rendering thread immediately after the matching pick.
// Inspect the most recent display without drawing or accumulating.
// The returned object is zero on a miss. Read the hit with cosmic_view_point.
COSMIC_API int32_t cosmic_view_pick_display(CosmicViewport*, float u, float v, uint64_t* object);
COSMIC_API int32_t cosmic_view_point(CosmicViewport*, uint32_t nearest, CosmicViewPoint*);
COSMIC_API int32_t cosmic_view_box(CosmicViewport*, float left, float top, float right, float bottom,
                                  uint64_t* ids, uint32_t capacity, uint32_t* count);
// Applied after sync to just this viewport. Restored before the next sync.
COSMIC_API int32_t cosmic_view_exclude(CosmicViewport*, const uint64_t*, uint32_t count);

typedef struct CosmicViewDrag {
    CosmicStamp expected;
    uint64_t object;
    CosmicMatrix local;
} CosmicViewDrag;

COSMIC_API int32_t cosmic_view_create(uint32_t flags, const char* cache, const char* application, CosmicViewport** output);
// A non-null source requires a build, release and new sync. A null
// source means a frame is available, even if the project later closes.
COSMIC_API int32_t cosmic_view_sync(CosmicRuntime*, CosmicViewport*, const CosmicViewDrag*, CosmicViewSource** source);
typedef struct CosmicViewMotion {
    const uint64_t* scripts;
    const void* frames; /* Borrowed array of CharacterFrame for this call. */
    uint32_t typeCount, count, slots, solverMiB, uploadMiB, gpuMiB;
} CosmicViewMotion;
COSMIC_API int32_t cosmic_view_sync_motion(CosmicRuntime*,CosmicViewport*,const CosmicViewDrag*,
                                           const CosmicViewMotion*,CosmicViewSource**);
// Publish the current level's starting game tick with the same world
// snapshot. Pass null motion for a project without character assets.
COSMIC_API int32_t cosmic_view_sync_game(CosmicRuntime*,CosmicViewport*,const CosmicViewDrag*,
                                         const CosmicViewMotion*,uint64_t gameOrigin,CosmicViewSource**);
// An edit-only timeline pose belongs to the pinned actor, which may
// differ from the current selection. Motion may be null for rigid scenes.
COSMIC_API int32_t cosmic_view_sync_pose(CosmicRuntime*,CosmicViewport*,const CosmicViewDrag*,
                                         const CosmicViewMotion*,CosmicViewSource**);
COSMIC_API int32_t cosmic_view_ui(CosmicViewport*,const void* commands,uint32_t count,
                                  const void* text,uint32_t units);
COSMIC_API int32_t cosmic_view_build(CosmicViewport*, const CosmicViewSource*, uint32_t width, uint32_t height);
// Optional transient lighting after sync. Ignored for a different stamp
// and cleared by the next sync, including a reused transform preview.
COSMIC_API int32_t cosmic_view_preview_lighting_v2(CosmicViewport*, CosmicStamp, const CosmicSceneEnvironment*, uint32_t bytes);
COSMIC_API void cosmic_view_release(CosmicViewSource*);
COSMIC_API int32_t cosmic_view_draw(CosmicViewport*, const CosmicViewRequest*, uint32_t* pixels,
                                    uint32_t count, CosmicViewFrame* output);
// Same BGRA rows as cosmic_view_draw, owned by the display. Finish reading
// before rendering, synchronizing, reconfiguring, exporting or closing it.
// Statistics, readings and picks leave the buffer intact.
COSMIC_API int32_t cosmic_view_draw_mapped(CosmicViewport*, const CosmicViewRequest*, const uint32_t** pixels,
                                           uint32_t count, CosmicViewFrame* output);
// An accepted reservation extends the last mapped image through the next
// same-size draw. Complete reads before a rebuild, export or new reservation.
COSMIC_API int32_t cosmic_view_retain_display(CosmicViewport*, uint32_t* retained);
COSMIC_API void cosmic_view_close(CosmicViewport*);
COSMIC_API uint32_t cosmic_view_errors(void);

typedef struct CosmicSceneVersions {
    uint64_t content, lastId, outline, assets;
} CosmicSceneVersions;
typedef struct CosmicOutlineItem {
    uint64_t id, parent;
    const char* name;
    uint32_t bytes, flags;
} CosmicOutlineItem;
/* The caller must copy the names before releasing the project lock. */
COSMIC_API int32_t cosmic_studio_versions(CosmicRuntime*, CosmicSceneVersions*);
COSMIC_API int32_t cosmic_studio_branches(CosmicRuntime*, CosmicStamp, const uint64_t* roots,
                                          uint32_t count, uint32_t copy, uint64_t* results);
COSMIC_API int32_t cosmic_studio_outline(CosmicRuntime*, uint32_t offset, CosmicOutlineItem*, uint32_t count);
typedef struct CosmicOutlineRange {
    uint32_t first, removed, inserted;
} CosmicOutlineRange;
/* UINT32_MAX requests a full read, zero is a valid no-op. */
COSMIC_API int32_t cosmic_studio_outline_patch(CosmicRuntime*, uint64_t since, CosmicOutlineRange*,
                                               uint32_t capacity, uint32_t* count);
COSMIC_API int32_t cosmic_studio_outline_range(CosmicRuntime*, uint64_t since, CosmicOutlineRange*);
COSMIC_API int32_t cosmic_studio_outline_changes(CosmicRuntime*, uint64_t since, CosmicOutlineItem*,
                                                uint32_t capacity, uint32_t* count);
/* The pending load must stay alive and uncommitted while copying names. */
COSMIC_API int32_t cosmic_studio_outline_candidate(CosmicSceneLoad*, uint32_t offset, CosmicOutlineItem*,
                                                  uint32_t count);
COSMIC_API int32_t cosmic_studio_outline_level(CosmicLevel*, uint32_t offset, CosmicOutlineItem*,
                                              uint32_t count);

// Elapsed time, catch-up limits, held actions and tap edges use the same
// native clock and bindings as the player. The caller serializes access.
typedef struct CosmicStudioClock CosmicStudioClock;
typedef struct CosmicStudioKey { uint16_t source, action; } CosmicStudioKey;
typedef struct CosmicStudioControllers CosmicStudioControllers;
typedef struct CosmicStudioPad {
    uint32_t device, buttons;
    int16_t x, y, leftTrigger, rightTrigger;
} CosmicStudioPad;
typedef struct CosmicStudioBatch {
    uint64_t dropped;
    uint32_t count, waitNanoseconds;
    CosmicTickInput input;
} CosmicStudioBatch;
COSMIC_API int32_t cosmic_studio_clock(const CosmicStudioKey*, uint32_t count, CosmicStudioClock**);
COSMIC_API void cosmic_studio_key(CosmicStudioClock*, uint32_t source, int32_t down);
// Open, sample and close on the UI thread. Submit a copy to the input clock.
COSMIC_API int32_t cosmic_studio_controllers(CosmicStudioControllers**);
COSMIC_API void cosmic_studio_read_pad(CosmicStudioControllers*, CosmicStudioPad*);
COSMIC_API void cosmic_studio_close_controllers(CosmicStudioControllers*);
COSMIC_API void cosmic_studio_pad(CosmicStudioClock*, CosmicStudioPad);
COSMIC_API void cosmic_studio_cancel(CosmicStudioClock*);
COSMIC_API int32_t cosmic_studio_plan(CosmicStudioClock*, int64_t nanoseconds, CosmicStudioBatch*);
COSMIC_API void cosmic_studio_destroy(CosmicStudioClock*);

#ifdef __cplusplus
}
#endif
