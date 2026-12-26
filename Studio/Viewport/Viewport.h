#pragma once

#include <Interop/Runtime.h>
#include <Interop/PhysicalEvent.h>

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
COSMIC_API int32_t cosmic_studio_model_thumbnail(const CosmicViewSource*, const CosmicPrefab* model,
    uint32_t side, float yaw, float pitch, uint32_t* bgra, uint32_t count);
// Outputs side x side pixels. rasterSide is the actual sample dimension
// before any expansion needed to keep dense geometry within the CPU budget.
COSMIC_API int32_t cosmic_studio_preview(const CosmicViewSource*, const CosmicPrefab* model,
    uint64_t mesh, uint64_t material, uint32_t side, float yaw, float pitch, uint32_t* bgra,
    uint32_t count, uint32_t* rasterSide);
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
// Additional authored channels retained when forking a cooked surface.
typedef struct CosmicMaterialChannels {
    uint32_t blend, lighting;
    float red, green, blue;
    uint32_t colorSampler, surfaceSampler, normalSampler, emissionSampler, occlusionSampler;
} CosmicMaterialChannels;
COSMIC_API int32_t cosmic_studio_material_channels(const CosmicViewSource*, uint64_t material,
    CosmicMaterialChannels*, uint32_t size, uint8_t* lighting, uint32_t bytes);
// For independent specular-glossiness sampling, color stores diffuse,
// surface.z stores roughness and this returns sRGB specular reflectance.
COSMIC_API int32_t cosmic_studio_material_reflectance(const CosmicViewSource*, uint64_t material,
    uint32_t* present, uint8_t* reflectance, uint32_t bytes);
// Authored inputs are separate from the square working textures. Query
// lengths first, then copy individual encoded files from the same held view.
// Maps: color, finish, normal, emission, occlusion, coat, coat roughness,
// coat normal, transmission, roughness, metallic, opacity, height, shininess.
typedef struct CosmicMaterialSource {
    // Bits 0, 1, 2 indicate source data, scalar roughness, scalar metallic.
    // Bit 3 marks front-only solid shading even without source data.
    // Bit 4 uses the independent opacity socket and ignores base image alpha.
    uint32_t flags, lengths[14];
    float color[4], finish[4], normalScale, visibility;
    float coat, coatRoughness, coatNormalScale, transmission, ior;
    uint32_t coatSampler, coatRoughnessSampler, coatNormalSampler, transmissionSampler;
    uint32_t channel[5], invert[5], sampler[5];
    float scale[5];
} CosmicMaterialSource;
// Pass &images.source and sizeof(CosmicMaterialImages) to additionally
// query sharing within the held view. Each zero-based owner is either
// this map or an earlier map of the same length. Empty maps own themselves.
typedef struct CosmicMaterialImages {
    CosmicMaterialSource source;
    uint32_t owners[14];
} CosmicMaterialImages;
// Appended rows for physical material extensions. Lengths, owners and
// sampler flags cover maps 14..23 in MaterialMap order. Owner IDs are
// absolute across all 24 maps. Factors follow opticalFactors in Material.hpp.
typedef struct CosmicMaterialOptics {
    CosmicMaterialImages base;
    uint32_t mask, lengths[10], owners[10], samplers[10];
    float factors[24];
} CosmicMaterialOptics;
// MaterialMap order. Apply gain and bias in the input's linear color
// space before multiplying by its factor. Halo is normal-view opacity.
typedef struct CosmicMaterialAdjustments {
    CosmicMaterialOptics optics;
    float bias[24], gain[24], halo;
} CosmicMaterialAdjustments;
// Optional affine table in sampler-coordinate order. A zero count means
// that the sampler coordinates address the mesh's vertex streams directly.
typedef struct CosmicMaterialMappings {
    CosmicMaterialAdjustments adjustments;
    uint32_t count, source[24];
    float offset[48], scale[48], rotation[24];
} CosmicMaterialMappings;
// Optional versioned postfix operations. Each ordinary image occupies
// one of the first 24 map slots. Additional samples use consecutive slots
// starting at 24, with owners in the same absolute numbering scheme.
typedef struct CosmicMaterialPrograms {
    CosmicMaterialMappings mappings;
    uint32_t stepCount, rotationChannel;
    float rotationBias, rotationGain, rotationScale;
} CosmicMaterialPrograms;
// Additional scalar and RGB controls for material program targets 25
// (optical density) and 26 (transmission filter). A constant filter can
// also be present without any image operations. The first 24 map slots
// and all previous record sizes retain their original meaning.
typedef struct CosmicMaterialRefraction {
    CosmicMaterialPrograms programs;
    uint32_t mode, iorChannel, filterChannel;
    float iorBias, iorGain, filterBias, filterGain, filter[3];
} CosmicMaterialRefraction;
// Phase anisotropy accompanies the mutually exclusive scatter mode in
// the optics mask. Surface anisotropy keeps its own independent field.
typedef struct CosmicMaterialScattering {
    CosmicMaterialRefraction refraction;
    float scatterAnisotropy;
} CosmicMaterialScattering;
// V2 image slots 0..23 retain the original layout. Slot 24 and its
// additional UV transform are appended, preserving the legacy ABI.
// Expression operands follow slot 24 when using the V2 queries.
typedef struct CosmicMaterialRetroreflection {
    CosmicMaterialScattering scattering;
    float retroreflection;
    uint32_t length, owner, sampler;
    float bias, gain;
    uint32_t source;
    float offset[2], scale[2], rotation;
} CosmicMaterialRetroreflection;
typedef struct CosmicMaterialStep {
    uint32_t target, op, sampler, length, owner;
    float opacity;
} CosmicMaterialStep;
typedef struct CosmicMaterialAffineStep {
    CosmicMaterialStep input;
    float affine[6]; // Destination UV rows. Identity for ordinary operands.
} CosmicMaterialAffineStep;
// stepSize selects either record. The shorter form is available only
// when no operation would lose a texture mapping.
COSMIC_API int32_t cosmic_studio_material_program_v1(const CosmicViewSource*, uint64_t material,
    void* steps, uint32_t count, uint32_t stepSize);
COSMIC_API int32_t cosmic_studio_material_program_v2(const CosmicViewSource*, uint64_t material,
    void* steps, uint32_t count, uint32_t stepSize);
COSMIC_API int32_t cosmic_studio_material_source(const CosmicViewSource*, uint64_t material,
    CosmicMaterialSource*, uint32_t size);
COSMIC_API int32_t cosmic_studio_material_image(const CosmicViewSource*, uint64_t material,
    uint32_t map, uint8_t* encoded, uint32_t bytes);
COSMIC_API int32_t cosmic_studio_material_image_v2(const CosmicViewSource*, uint64_t material,
    uint32_t map, uint8_t* encoded, uint32_t bytes);
// Blend linear, unassociated RGBA planes in-place for a material preview.
// First and count address a tile of the canonical unit-square swatch.
COSMIC_API int32_t cosmic_studio_material_layer_v1(float* under, const float* over,
    uint32_t first, uint32_t count, uint32_t side, uint32_t width, uint32_t height,
    uint32_t instruction, uint32_t op, float opacity);
COSMIC_API int32_t cosmic_studio_material_layer_v2(float* under, const float* over,
    uint32_t first, uint32_t count, uint32_t side, uint32_t width, uint32_t height,
    uint32_t instruction, uint32_t op, float opacity, uint32_t sampler, const float* affine);
// Compressed material input metadata. The format is 3 for WebP or 4 for Basis KTX2.
COSMIC_API int32_t cosmic_studio_material_extent(const uint8_t* encoded, uint32_t bytes,
    uint32_t* width, uint32_t* height, uint32_t* format);
// Native metadata also covers PNG (1), JPEG (2) and DDS (5). Component bits
// describe the working buffer required to retain the decoded samples.
COSMIC_API int32_t cosmic_studio_material_extent_v2(const uint8_t* encoded, uint32_t bytes,
    uint32_t* width, uint32_t* height, uint32_t* format, uint32_t* componentBits);
// Distinguish RG data from normal XY, so only maps with a reconstructed
// third channel occupy a second working plane when shared across inputs.
COSMIC_API int32_t cosmic_studio_material_extent_v3(const uint8_t* encoded, uint32_t bytes,
    uint32_t* width, uint32_t* height, uint32_t* format, uint32_t* componentBits, uint32_t* redGreen);
// Extended-range maps must be evaluated using material_input_float.
COSMIC_API int32_t cosmic_studio_material_extent_v4(const uint8_t* encoded, uint32_t bytes,
    uint32_t* width, uint32_t* height, uint32_t* format, uint32_t* componentBits, uint32_t* redGreen,
    uint32_t* floating);
// Match the cooker's working layer for swatches and graph evaluation.
// Flags are 1 for sRGB, 2 for alpha coverage and 4 for a tangent-space
// normal map. Zero side validates the encoded input.
COSMIC_API int32_t cosmic_studio_material_input(const uint8_t* encoded, uint32_t bytes,
    uint32_t sampler, uint32_t flags, uint32_t side, uint8_t* rgba, uint32_t count);
COSMIC_API int32_t cosmic_studio_material_input16(const uint8_t* encoded, uint32_t bytes,
    uint32_t sampler, uint32_t flags, uint32_t side, uint16_t* rgba, uint32_t components);
COSMIC_API int32_t cosmic_studio_material_input16_v2(const uint8_t* encoded, uint32_t bytes,
    uint32_t sampler, uint32_t flags, uint32_t side, uint16_t* rgba, uint32_t components,
    const float* affine);
COSMIC_API int32_t cosmic_studio_material_input_float(const uint8_t* encoded, uint32_t bytes,
    uint32_t sampler, uint32_t flags, uint32_t side, float* rgba, uint32_t components,
    const float* affine);
// Null reflectance keeps metallic-roughness shading with authored sampling.
// A caller may pass &preview.channels and sizeof(CosmicMaterialPreview)
// for single-sided solids. The original CosmicMaterialChannels remains valid.
typedef struct CosmicMaterialPreview {
    CosmicMaterialChannels channels;
    uint32_t frontOnly;
} CosmicMaterialPreview;
// Optional postfix opacity preview. Sample steps select a linear RGBA16
// plane and a material UV slot, or a full vertex stream with bit 24 set.
// Width and height describe the original file for stable dissolve noise.
typedef struct CosmicPreviewMapping {
    uint32_t source;
    float offset[2], scale[2], rotation;
} CosmicPreviewMapping;
typedef struct CosmicPreviewStep {
    uint32_t op, sampler, image, width, height;
    float opacity, affine[6];
} CosmicPreviewStep;
typedef struct CosmicOpacityPreview {
    CosmicMaterialPreview preview;
    uint32_t stepCount, imageCount, side, mappingCount, channel, invert, complement, components;
    float scale, bias, gain;
    const CosmicPreviewStep* steps;
    const CosmicPreviewMapping* mappings;
    const uint16_t* rgba;
    // Optional tail. A separate alpha socket uses this unquantized color
    // factor times halo instead of the alpha byte in the base swatch.
    uint32_t independent;
    float baseAlpha;
    // Alternative to the normalized plane for signed or HDR masks.
    // Exactly one of rgba and linear supplies all imageCount planes.
    const float* linear;
} CosmicOpacityPreview;
COSMIC_API int32_t cosmic_studio_surface_specular(const CosmicViewSource*, uint64_t mesh, uint32_t side,
    float yaw, float pitch, uint32_t* bgra, uint32_t count, const uint8_t* color, const uint8_t* surface,
    uint32_t bytes, uint32_t textureSide, float cutoff, const CosmicSurfaceProfile*, uint32_t profileBytes,
    const uint8_t* reflectance, const CosmicMaterialChannels*, uint32_t channelBytes);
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
       COSMIC_VIEW_LIGHT_MASK = 192, COSMIC_VIEW_ORTHOGRAPHIC = 256, COSMIC_VIEW_GAME = 512 };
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
// Projection-aware display. Preserve the original wire layouts above for
// hosts that only supply an eye, target, up and vertical field of view.
typedef struct CosmicViewCameraV2 {
    CosmicViewCamera pose;
    float nearClip, farClip, orthographicHeight, aspectRatio;
} CosmicViewCameraV2;
typedef struct CosmicViewRequestV2 {
    uint32_t width, height, flags, samples;
    CosmicViewCameraV2 orbit;
    float u,v;
} CosmicViewRequestV2;
typedef struct CosmicViewFrameV2 {
    CosmicStamp stamp;
    uint64_t picked;
    uint32_t hasCamera, errors;
    CosmicViewCameraV2 camera;
} CosmicViewFrameV2;
enum { COSMIC_VIEW_VALIDATE = 1, COSMIC_VIEW_RASTER = 2, COSMIC_VIEW_QUALITY_SHIFT = 2,
       COSMIC_VIEW_PREFER_VOLUME = 16, COSMIC_VIEW_HARDWARE = 32, COSMIC_VIEW_SOFTWARE = 64,
       COSMIC_VIEW_TRACE_PLAY = 128, COSMIC_VIEW_DIAGNOSTIC_SHIFT = 8,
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
    uint64_t requiredLights, lightCapacity;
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
COSMIC_API int32_t cosmic_view_create_v2(uint32_t flags,const char* cache,const char* application,
                                         const char* assets,CosmicViewport** output);
COSMIC_API int32_t cosmic_bake_panorama(const char* source,const char* destination);
COSMIC_API int32_t cosmic_validate_frame_program(const char* source);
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
// The active object defines the handle. Each supplied transform addresses
// one selected root, omitting children carried by another selected branch.
COSMIC_API int32_t cosmic_view_sync_selection(CosmicRuntime*,CosmicViewport*,const CosmicViewDrag* active,
    const CosmicViewDrag* roots,uint32_t count,const CosmicViewMotion*,uint64_t gameOrigin,CosmicViewSource**);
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
COSMIC_API int32_t cosmic_view_preview_particles(CosmicViewport*,CosmicStamp,uint64_t id,
                                                 const CosmicParticleState*,uint32_t bytes);
COSMIC_API void cosmic_view_release(CosmicViewSource*);
COSMIC_API int32_t cosmic_view_draw_v2(CosmicViewport*,const CosmicViewRequestV2*,uint32_t* pixels,
                                       uint32_t count,CosmicViewFrameV2* output);
COSMIC_API int32_t cosmic_view_draw_mapped_v2(CosmicViewport*,const CosmicViewRequestV2*,const uint32_t** pixels,
                                              uint32_t count,CosmicViewFrameV2* output);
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
// Drain ordered pad events, then reconcile held state. Renew on focus acquisition.
COSMIC_API int32_t cosmic_studio_inputs(CosmicStudioControllers*, CosmicPhysicalEvent*, uint32_t capacity,
                                      int32_t renew, uint32_t* count, uint32_t* connected);
COSMIC_API void cosmic_studio_close_controllers(CosmicStudioControllers*);
COSMIC_API void cosmic_studio_pad(CosmicStudioClock*, CosmicStudioPad);
COSMIC_API void cosmic_studio_cancel(CosmicStudioClock*);
COSMIC_API int32_t cosmic_studio_plan(CosmicStudioClock*, int64_t nanoseconds, CosmicStudioBatch*);
COSMIC_API void cosmic_studio_destroy(CosmicStudioClock*);

#ifdef __cplusplus
}
#endif
