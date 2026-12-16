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
typedef struct CosmicViewCamera {
    float x,y,z, targetX,targetY,targetZ, upX,upY,upZ, fov;
} CosmicViewCamera;
enum { COSMIC_VIEW_ORBIT = 1, COSMIC_VIEW_PICK = 2, COSMIC_VIEW_CUT = 4, COSMIC_VIEW_SNAPSHOT = 8 };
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
enum { COSMIC_VIEW_VALIDATE = 1, COSMIC_VIEW_RASTER = 2 };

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
COSMIC_API int32_t cosmic_view_ui(CosmicViewport*,const void* commands,uint32_t count,
                                  const void* text,uint32_t units);
COSMIC_API int32_t cosmic_view_build(CosmicViewport*, const CosmicViewSource*, uint32_t width, uint32_t height);
COSMIC_API void cosmic_view_release(CosmicViewSource*);
COSMIC_API int32_t cosmic_view_draw(CosmicViewport*, const CosmicViewRequest*, uint32_t* pixels,
                                    uint32_t count, CosmicViewFrame* output);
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
typedef struct CosmicStudioBatch {
    uint64_t dropped;
    uint32_t count, waitNanoseconds;
    CosmicTickInput input;
} CosmicStudioBatch;
COSMIC_API int32_t cosmic_studio_clock(const CosmicStudioKey*, uint32_t count, CosmicStudioClock**);
COSMIC_API void cosmic_studio_key(CosmicStudioClock*, uint32_t source, int32_t down);
COSMIC_API void cosmic_studio_cancel(CosmicStudioClock*);
COSMIC_API int32_t cosmic_studio_plan(CosmicStudioClock*, int64_t nanoseconds, CosmicStudioBatch*);
COSMIC_API void cosmic_studio_destroy(CosmicStudioClock*);

#ifdef __cplusplus
}
#endif
