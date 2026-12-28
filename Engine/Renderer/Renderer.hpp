#pragma once

#include <Assets/Mesh.hpp>
#include <Assets/Material.hpp>
#include <Assets/TextureExpression.hpp>
#include <Core/Particles.hpp>
#include <Core/LightBudget.hpp>
#include <Assets/TriangleHierarchy.hpp>
#include <Renderer/Film.hpp>
#include <Renderer/Camera.hpp>
#include <Renderer/TextureStreaming.hpp>
#include <Renderer/Photography.hpp>
#include <Renderer/Atmosphere.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <functional>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;

namespace cosmic {

class RenderScene;
namespace ui { struct Presentation; }
struct SceneMaterial;
class DeformationLayout;
struct Environment;
class FrameProgram;
struct SurfaceAtlas;

struct TextureArray {
    uint32_t size{};
    std::span<const uint8_t> rgba;
};

struct NativeTextureEdit;
// One complete RGBA8 layer per nonempty resident channel. For imported
// assets supply the same native update on every layer in the batch.
// Explicit resident edits without it override only the supplied channels.
struct TexturePatch {
    uint32_t layer{};
    std::span<const uint8_t> color, surface;
    std::shared_ptr<const NativeTextureEdit> native{};
};

// Restrict the compiled light sampling paths only for scenes that can
// guarantee the shape of every local light for the pipeline's lifetime.
enum class LocalLights : uint32_t { Mixed, Spheres, Meshes };

// An optional identity shared by an immutable geometry library and the
// scenes that refer to its mesh and layer indices. No GPU objects here.
struct GeometryIdentity final {};
using GeometryKey = std::shared_ptr<const GeometryIdentity>;

namespace cards { class PreparedSurface; }
namespace content { class LevelView; }
enum class GeometryStage : uint8_t { Direct, Waiting, Textures, Library, Ready };
struct GeometryProgress {
    GeometryStage stage{};
    uint64_t bytes{};
};
struct SurfacePlan {
    uint32_t storageRange{};
    bool coverage{}, layers{};
    bool operator==(const SurfacePlan&) const = default;
};

struct VertexColorRange {
    uint32_t firstVertex{}, count{};
};
struct VertexUVRange {
    uint32_t firstVertex{}, count{}, stride{};
};

// Native-resolution maps accompany the low-detail working layers.
// Dimensions are independent, including non-square and odd-sized images.
// Callers supply tightly concatenated mip levels, largest first.
// Normalized RGBA is byte or wide uint16_t. Linear floating channels
// use little-endian binary16 or binary32 in the indicated layout.
// A geometry upload consumes one image at a time and retains no spans.
struct NativeTextures {
    struct Image {
        uint32_t width{}, height{};
        bool srgb{};
        std::function<void(std::span<uint8_t>)> decode;
        bool wide{};
        FloatTexture floating{};
        uint32_t cells() const noexcept {
            return floating==FloatTexture::Rgba32 ? 4u : wide ? 2u : 1u;
        }
        uint64_t mipBytes() const noexcept {
            uint64_t count{};
            for (auto w=width,h=height;w||h;w>>=1,h>>=1)
                count+=uint64_t(w ? w : 1)*(h ? h : 1);
            return count*4*cells();
        }
    };
    struct Motion {
        bool active{},cutoff{},coat{},transmission{},thickness{};
    };
    struct Layer {
        std::array<uint32_t,materialMapCount> images{}; // one-based, zero uses the working layer
        TextureExpressions expressions;
        std::vector<uint32_t> expressionImages;
        MaterialFactors factors;
        bool active{}, alpha{}, specular{};
        Motion motion{};
    };
    std::vector<Image> images;
    std::vector<Layer> layers;
    uint64_t sourceBytes{};
};

// A stable layout needs only the changed image chains and a directory
// update. If dimensions or sharing change, build the new pages privately
// before publishing any part of the batch.
struct NativeTextureEdit {
    struct Replacement {
        uint32_t index{};
        std::vector<uint8_t> pixels;
    };
    std::shared_ptr<const NativeTextures> source;
    std::vector<Replacement> images;
    bool rebuild{};
};

struct Geometry {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    TextureArray baseColor{};
    TextureArray surface{};
    const Environment* environment{}; // Null selects the built-in unit-illuminance sky.
    const SurfaceAtlas* surfaces{};
    // Invoked at renderer creation only if software traversal is selected.
    std::function<TriangleHierarchy()> softwareGeometry{};
    // Opt into the ray fast path only if every material is unmasked. The
    // renderer rejects incompatible draws, including later material edits.
    bool opaqueQueries{};
    // Opt out only if no draw will require the thin textile BSDF.
    bool thinSheets = true;
    LocalLights localLights = LocalLights::Mixed;
    // Optional bind-pose data shared with every scene using this geometry.
    std::shared_ptr<const DeformationLayout> deformation;
    GeometryKey library{};
    // When present the two texture arrays contain resident low mips.
    // The source is copied during creation and supplies finer layers.
    std::shared_ptr<const TextureSource> textures{};
    // Optional CPU analysis for this immutable library. A renderer with
    // different features or limits computes its own analysis instead.
    std::shared_ptr<const cards::PreparedSurface> preparedSurface{};

    // Specialize away solid-angle sampling when the library has no
    // small emitting meshes. Directional sampling remains valid if a
    // smaller source is supplied later.
    static constexpr uint32_t angularTriangleLimit = 12;
    bool angularEmitters = true;
    // Optional immutable primitive order and local bounds. Borrowed
    // during creation for hardware ray planning, independent of GI.
    std::span<const MeshPrimitive> rayPrimitives{};
    // Explicit camera, lighting and UI only. The renderer binds its own
    // minimum descriptor storage and accepts no indexed draws.
    bool backgroundOnly{};
    // Optional resident RGBA8 array. RGB stores sRGB emission tint.
    // Alpha stores linear ambient visibility. Only used layers are kept.
    TextureArray lighting{};
    // Consecutive linear RGBA values for the listed vertex ranges.
    // Omitted ranges default to opaque white, even on mixed models.
    std::span<const VertexColorRange> vertexColorRanges{};
    std::span<const glm::vec4> vertexColors{};
    // Disable when every bound scene uses default texture samplers,
    // no authored emission factors and no ambient-occlusion maps.
    bool extendedMaterials = true;
    std::shared_ptr<const NativeTextures> nativeTextures{};
    // Three independently masked color passes are needed only when a
    // library contains surfaces with full RGB transmittance.
    bool transmissiveMaterials{};
    std::span<const VertexColorRange> tangentRanges{};
    std::span<const glm::vec4> vertexTangents{};
    std::span<const VertexUVRange> uvRanges{};
    std::span<const glm::vec2> additionalUV{};
    // Disable these paths only when every compatible material table
    // excludes alpha cutoffs or authored front-only lighting respectively.
    bool alphaTests=true, singleSided=true;
    // Precompile conventional alpha, pane and decal shading when the
    // initial library uses it. Later tables can still request the pass.
    bool prewarmOverlays = true;

    // Optional source usage for capture, transport and lighting gathers.
    // Own the summary so model edits cannot invalidate a staged binding.
    // An empty summary requests the complete shader. Runtime catalogs
    // and light projections are checked before using a narrower one.
    struct SurfaceMaterials {
        std::vector<uint8_t> sources;
        bool candidates{}, alphaTests{}, singleSided{};
        static SurfaceMaterials collect(std::span<const SceneMaterial> materials, size_t layers);
    } surfaceMaterials{};

    // Call after binding nativeTextures when the full material catalog is
    // known. Include unassigned alternatives and possible animation states.
    // Leave the conservative defaults for open-ended scene providers.
    void configureMaterials(std::span<const SceneMaterial> materials);

    bool usesOpticalLayers() const noexcept {
        constexpr uint32_t mask=MaterialOptics::sheenBit|MaterialOptics::iridescenceBit|
                                MaterialOptics::anisotropyBit|MaterialOptics::diffuseBit;
        if (nativeTextures)
            for (const auto& layer:nativeTextures->layers)
                if (layer.active && ((layer.factors.physical.shaderLayers(layer.motion.active)&mask) ||
                    (layer.factors.physical.mask&MaterialOptics::retroreflectionBit))) return true;
        return false;
    }

    bool usesClearcoat() const noexcept {
        if (nativeTextures)
            for (const auto& layer:nativeTextures->layers)
                if (layer.active && (layer.motion.coat || layer.factors.film.coat>0)) return true;
        return false;
    }
};

struct DeferredShaders {
    std::span<const uint32_t> resolve, lighting, gbufferVertex, gbufferFragment;
};

struct RayShaders {
    std::span<const uint32_t> lighting{}, overlay{}, reference{};
    std::span<const uint32_t> surfaceCapture{}, surfaceUpdate{}, cacheLighting{}, gather{}, cacheOverlay{}, filteredLighting{};
    std::span<const uint32_t> mediumUpdate{}, gatherFilm{};
    // When supplied, gather and gatherFilm return two indirect targets.
    // A separate shader writes local illumination and solar visibility.
    std::span<const uint32_t> gatherDirect{}, gatherDirectFilm{};
    // Optional forward overlay that samples the cache without filtered lighting targets.
    std::span<const uint32_t> rawCacheOverlay{};
    // Optional compute path for split indirect lighting. Supply all three
    // stages together. The original fullscreen shaders remain the fallback.
    std::span<const uint32_t> classify{}, grouped{}, groupedFilm{};
    // Opt in only when all cache readers use the tagged chart addresses
    // and depth intervals defined in SurfaceCache.slang.
    bool indexedLayers{};
    // Optional entry for cache debug views. Avoid compiling a full
    // lighting path when inspecting a single stored quantity.
    std::span<const uint32_t> cacheInspector{};
    // Optional software receiver selection. The matching capture
    // program reads the compacted lane IDs from the task table tail.
    std::span<const uint32_t> selectReceivers{};
    // Capture understands the optional fixed-source irradiance tail
    // and stream checkpoint. Leave false for older custom stages.
    bool stationaryIrradiance{};
    // All ray stages use traced solar visibility. No program in the
    // selected pipeline may then read the sun map at set 0 binding 2.
    // Custom packs keep the depth pass by default.
    bool tracedSun{};
    // Optional direct-light ray shaders that read a voxel irradiance
    // field. Its integration stage still needs the raster sun map.
    std::span<const uint32_t> voxelLighting{}, voxelOverlay{};
    // Optional first pass over broad receivers. The grouped shader then
    // resolves sharp reflections and any pixels deferred by this pass.
    std::span<const uint32_t> groupedBroad{};
    // Optional companion for broad, transmitting sheets.
    std::span<const uint32_t> groupedSheet{};
    // Optional narrow sheet pass. Shares a fifth counter with the
    // general film shader for paths requiring the full integrator.
    std::span<const uint32_t> groupedSharpSheet{};
    // Optional hardware motion selector. The paired capture program
    // reads packed lane IDs from the outgoing bounce buffer.
    std::span<const uint32_t> selectMotion{};
    // Optional narrow opaque pass. Its presence enables the sixth
    // counter. Panes and uncached hits still use the full integrator.
    std::span<const uint32_t> groupedSharp{};
    // Capture and selectMotion share an optional per-receiver word of
    // fixed mesh light sample states. Requires hardware ray queries.
    bool fixedEmitterReplay{};
    // Hardware stages decode the low pane bit and the 23-bit triangle
    // base in the instance SBT offset, including on candidate hits.
    bool partitionedTriangles{};
    // The hardware motion selector retains fixed tasks with bit 16
    // set even when a previous blocker suppressed all their links.
    // With simultaneous rigid and deforming motion it also supports
    // the rigid beam mask in task.w, capture's optional table in
    // motionCells and per-receiver history invalidation in bit 18.
    bool selectInvalidated{};
    // Optional short path for water over a broad substrate. Uses
    // the narrow sheet queue layout. Both stages must honor bit 4
    // in the specialization mask for disjoint ownership.
    std::span<const uint32_t> groupedCoat{};
    // Save stationary light prefixes alongside deformation visibility
    // links. The mobile suffix must have distinct source bits.
    bool stationaryWithLinks{};
    // Classify and both sheet programs agree on bit 5. The first
    // program publishes diffuse light for narrow sheets. The second
    // completes the reflection or sends the whole pixel for one retry.
    bool pairedSheetGather{};
    // The surface programs only access shadow/pane ray hits,
    // surface charts and materials referenced by the lighting table.
    bool surfaceMaterialMask{};
    // Optional first stage of a surface bounce. It writes completed
    // histories or pending receivers to the output slot. Supply only
    // with an update shader that understands resolvePending.
    std::span<const uint32_t> surfaceLookup{};
    // The indirect and direct gathers read primary surfaces from the
    // G-buffer. Their ray hits and light sources use the same material
    // subset as surface transport. Custom programs opt in separately.
    bool gatherMaterialMask{};
    // Optional matched pair for pending paths. Trace writes five full
    // precision history records per lane in a temporary output range.
    // Resolve shades the same batch before the next one reuses it.
    std::span<const uint32_t> surfaceTrace{}, surfaceResolve{};
    // Compile without the extended material directory on texture-array
    // scenes. Selection uses the complete binding, never a per-view mask.
    std::span<const uint32_t> surfaceResidentResolve{};
};

// A textured pipeline may check its material ABI once per immutable
// scene table before the first upload. The second argument is the number
// of bound texture layers. Throw on invalid data.
using MaterialCheck = void (*)(std::span<const SceneMaterial>, uint32_t);

struct VoxelShaders {
    std::span<const uint32_t> clear, voxelize, integrate, forward, lighting;
};

struct ShaderPair {
    std::span<const uint32_t> vertex;
    std::span<const uint32_t> fragment;
    std::span<const uint32_t> shadowVertex{};
    DeferredShaders deferred{};
    std::span<const uint32_t> skyFragment{};
    RayShaders rays{};
    RayShaders software{};
    std::span<const uint32_t> cutoutShadowVertex{}, cutoutShadowFragment{}, cacheOverlayVertex{};
    MaterialCheck validateMaterials{};
    bool streamTextures{}; // Understands the standard material pool addresses.
    bool halfTextures{}; // Also decodes mip-1 slots at material bindings 11 and 12.
    bool decalHistory{}; // Decal vertices use the standard instance and view projection.
    VoxelShaders voxels{}; // Optional sky visibility and indirect sunlight without a surface atlas.
    // Supports the compact GPU history in Deferred.slang. Bind UVs
    // must come from the live vertex stream when this is enabled.
    bool packedPoseHistory{};
    // Opaque outputs supply motion, prior depth and material travel as
    // in StandardDeferred.slang, also when using direct or voxel lighting.
    bool motionVectors{};
    // With packedPoseHistory, also read the three FP32 position,
    // normal and previous-position arrays in Deferred.slang.
    bool planarPoseHistory{};
    // Standard scene vertices pull index/vertex streams directly when
    // a complete UV layout cannot fit the fixed-function varyings.
    bool pullRasterUVs{};
};

struct Draw {
    MeshRange mesh;
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 position{};
    float scale = 1;
    glm::vec4 material{1};
    bool castShadow = true;
    bool alphaBlend = false;
    uint32_t instanceSlot{}, materialIndex{}, primitiveIndex{};
    bool masked{}; // Raster and ray coverage test for alpha cutouts or authored front faces.
    bool thinSheet{}, emissive{}, pane{}, decal{};
    // Keep a hidden packet's ordinal, bindings and surface reservation.
    // Culling, light extraction, shadow and ray work must skip it.
    bool hidden{};
    bool sourceAlpha{};
    bool transmission{};
    MeshTopology topology{};
    constexpr bool surface() const { return topology==MeshTopology::Triangles; }
    constexpr bool ordered() const { return pane || sourceAlpha || transmission; }

    // Both traversal backends use the same instance masks. Reserve bit 2
    // for the software coverage flag. Decorative layers never block light.
    constexpr uint8_t rayMask() const {
        // Points and lines have a one-pixel raster footprint and no world
        // area. They cannot act as ray occluders or emitting triangles.
        if (hidden || !surface()) return 0;
        if (pane) return 8;
        if (transmission) return 3; // A real surface on both camera and lighting paths.
        if (decal || sourceAlpha) return 16;
        if (alphaBlend) return 0;
        return castShadow ? 3 : 2;
    }
};

enum class ToneMap : uint32_t { ACES, AgX, Filmic, Neutral };

// An area-weighted alias table on world-space triangles. The alternate
// is relative to the selected group, independent of the scene packet ID.
struct LightTriangle {
    glm::vec3 a;
    float threshold;
    glm::vec3 u;
    uint32_t alternate;
    glm::vec3 v;
    uint32_t paint{}; // One-based index into Lighting::emitterPaint, zero for uniform sources.
    bool operator==(const LightTriangle&) const = default;
};
static_assert(sizeof(LightTriangle) == 48 && offsetof(LightTriangle,u) == 16 && offsetof(LightTriangle,v) == 32);

// Preserve the base UV and linear tint of the original triangle as it
// moves through area partitioning. The two words pack RG and BA as UNORM16.
struct EmitterVertex {
    glm::vec2 uv{};
    glm::uvec2 tint{};
    bool operator==(const EmitterVertex&) const = default;
};
struct EmitterPaint {
    EmitterVertex a,b,c;
    bool operator==(const EmitterPaint&) const = default;
};
static_assert(sizeof(EmitterPaint)==sizeof(LightTriangle) && offsetof(EmitterVertex,tint)==8);

// Preintegrated facing weights for four directional triangle groups.
// End offsets are relative to the source, with any remaining triangles
// sampled as an undirected tail. Zero initialization selects one group.
struct EmitterGuide {
    // Areas of groups 1 through 4 (residual), in order. Subtract their
    // sum from the total for the dominant group, preserving tiny emitters.
    glm::vec4 x{}, y{}, z{}, offset{}, areas{};
    glm::uvec4 end{};
    bool operator==(const EmitterGuide&) const = default;
};
static_assert(sizeof(EmitterGuide) == 96 && offsetof(EmitterGuide,end) == 80);

struct EmitterRange {
    uint32_t first{}, count{}, instanceSlot{};
    float area{};
    EmitterGuide guide{};
    bool operator==(const EmitterRange&) const = default;
};

// Direction points away from the source. Half angles in radians.
struct SpotCone {
    glm::vec3 direction{0,-1,0};
    // Retain distinct half angles until the attenuation slope is computed.
    double inner{}, outer{}; // Both zero selects an omnidirectional source.
    bool operator==(const SpotCone&) const = default;
};

struct PointLight {
    glm::vec3 position;
    float range; // meters
    glm::vec3 intensity; // linear Rec.709 candela
    float sourceRadius; // enclosing radius for a mesh source
    EmitterRange mesh{}; // count == 0 selects a spherical source
    SpotCone spot{}; // Spherical sources only. Intensity is peak candela inside the cone.
    // For animated analytic lights, preserve list order between frames.
    // Small position and aim changes can reuse indirect light.
    bool moving{};
    // Manual mesh lights cover the entire instance. Material sources
    // resolve by both instance and material across packet reordering.
    uint32_t emitterMaterial=UINT32_MAX;
    float textureScale{}; // Radiance per unit of sampled linear base color.
    bool directional{}; // Parallel beam along spot.direction, RGB illuminance in lux.
    LightEmission emission{};
    glm::mat3 frame{1}; // Local coordinates to world, before applying sourceRadius.
    uint32_t projectionMaterial=UINT32_MAX; // Spot filter in the current material catalog.
    float extent() const; // World bounding radius, including shear.
    bool operator==(const PointLight&) const = default;
};

struct Daylight {
    glm::vec3 direction{0.39f, 1.f, 0.164f}; // from surface to sun, Y up
    float angularRadius = 0.00465f; // radians
    glm::vec3 color{1.088f, 0.993f, 0.81f}; // linear Rec.709, normalized to unit luminance
    float skyRotation = 0; // radians from +X towards +Z
    glm::vec3 skyTint{1.f};
    Atmosphere atmosphere{};
    bool moving{}; // Continuous atmospheric sun path, with bounded inter-frame steps.
    // Optional camera-local coverage radii in world meters. Zero preserves
    // scene-wide fitting or the legacy fixed cloud projection.
    float shadowDistance{}, indirectDistance{}, cloudShadowDistance{};
    float rayDistance=150.f; // Maximum length of a secondary or solar ray.
    bool operator==(const Daylight&) const = default;
};

struct Lighting {
    float sunLux = 85000;
    float skyLux = 9000; // horizontal illuminance
    float ev100 = 11;
    float emissionScale = 1;
    float compensation = 0; // stops
    std::span<const PointLight> points{};
    Daylight daylight{};
    WaterFilm film{};
    std::span<const LightTriangle> triangles{};
    // Filled by MeshLights::bind. A manually authored rig can leave these
    // zero and manage the correspondence to its own sources.
    uint64_t emitterScene{}, emitterRevision{};
    std::span<const EmitterPaint> emitterPaint{};
};

// A height layer with a homogeneous base and an exponential falloff above
// it. Extinction is in inverse meters and the albedo is dimensionless.
struct Fog {
    float extinction{};
    float baseHeight{};
    float falloff = 0.1f;
    float radius = 36.f;
    glm::vec3 albedo{0.95f, 0.965f, 0.98f};
    float anisotropy = 0.48f;
    glm::vec3 center{}; // World-space clip sphere shared by camera, shadow and bounce rays.
    float reserved{};
    bool operator==(const Fog&) const = default;
};
static_assert(sizeof(Fog) == 48 && offsetof(Fog, albedo) == 16 && offsetof(Fog, center) == 32);

// The per-view target is evaluated in EV100, before exposure compensation.
struct ExposureMeter {
    float minEV = 1.f, maxEV = 16.f;
    float lowPercentile = 0.15f, highPercentile = 0.9f;
    float key = 0.18f, centerWeight = 0.75f;
    float speedUp = 3.f, speedDown = 1.5f; // stops/s outside the last stop
    bool manual = false;
};

// Exposure used by the completed display frame. The target and adapted
// value are EV100 before the separate artistic compensation, in stops.
struct DisplayExposure {
    float ev100{}, targetEV{}, compensation{};
    bool automatic{};
    bool operator==(const DisplayExposure&) const = default;
};

// The camera's optical response is applied after temporal reconstruction
// in exposed linear light. Intensity is the fraction redistributed by glare.
struct Lens {
    float bloom = 0.055f;
    float bloomAngle = 0.35f; // angular half-energy radius, degrees
    float vignette = 0.32f;
    float sharpness = 0.32f;
    float whiteBalance = 6504.f; // illuminant kelvin
    float tint{}; // green to magenta
    float localExposure{}; // 0..1, amount of edge-aware base compression
    float shadowContrast = 0.68f, highlightContrast = 0.42f; // retained base slope at full strength
};

// A centered box shutter. With a fixed pose for a shot, the caller can
// supply the camera one frame earlier without disturbing other histories.
struct Shutter {
    float fraction{}; // exposure duration / frame duration, 0 to 1
    std::optional<CameraPose> previous{};
};

// A render handle is valid for one slot generation in one scene.
struct InstanceHandle {
    uint64_t scene{};
    uint32_t slot{}, generation{};
    bool operator==(const InstanceHandle&) const = default;
};

// At most one sample on a submitted textured view. UV starts at the top
// left and must be in [0,1). Opaque and cutout surfaces are eligible.
// Decals and blended overlays do not intercept a selection.
struct PickRequest {
    glm::vec2 uv{};
    uint64_t id{}; // Caller-supplied correlation token
    bool includePanes{};
};

struct PickHit {
    InstanceHandle instance;
    uint32_t primitiveIndex{}; // Index into RenderScene::primitive()
    glm::vec3 world{};
    float depth{}; // Positive axial distance in meters
};

// Zero refers to the primary target in result metadata. Explicit viewport
// operations require a live handle returned by this renderer.
struct ViewportHandle {
    uint64_t id{};
    explicit operator bool() const { return id != 0; }
    bool operator==(const ViewportHandle&) const = default;
};

// An opaque, already tone-mapped camera image inside another view.
// Coordinates are normalized to the destination with a top-left origin.
struct ViewportLayer {
    ViewportHandle source;
    glm::vec2 origin{}, size{1};
    float border{}; // Inside edge in output pixels
    glm::vec3 color{1}; // Linear display RGB

    std::optional<glm::vec2> coordinates(glm::vec2 uv) const {
        if (!(size.x > 0 && size.y > 0)) return {};
        const auto local = (uv-origin)/size;
        if (!(local.x >= 0 && local.y >= 0 && local.x < 1 && local.y < 1)) return {};
        return local;
    }
};

struct ViewportInfo {
    uint32_t width{}, height{}; // Requested output size
    uint32_t rasterWidth{}, rasterHeight{}; // Zero before targets exist
    uint64_t targetRevision{};
    bool ready{}, pathTracing{};
    float renderScale = 1; // Requested raster scale, ignored while path tracing.
};

struct PickResult {
    uint64_t id{}, submissionId{}, geometryRevision{}, scene{}, worldRevision{};
    glm::vec2 uv{}; // Unjittered center of the sampled output pixel
    std::optional<PickHit> hit;
    ViewportHandle viewport;
};

struct View {
    glm::vec3 eye;
    glm::vec3 target;
    float verticalFovRadians;
    float time;
    bool cut = false; // Discard view-dependent history on the next submitted frame.
    Lighting lighting{};
    ToneMap toneMap = ToneMap::ACES;
    float apertureRadius{}; // meters, zero selects a pinhole
    float focusDistance = 5.f;
    Iris iris{};
    Shutter shutter{};
    bool resetTransport{}; // Explicit restart for controlled comparisons, independent of camera cuts.
    Fog fog{};
    Lens lens{};
    ExposureMeter meter{};
    float deltaSeconds = 1.f/60;
    std::optional<ExposureSlice> exposure{}; // Explicit path-traced shutter state, already evaluated at its sample time.
    glm::vec3 up{0,1,0};
    std::optional<PickRequest> pick{};
    std::span<const ViewportLayer> layers{}; // Draw in order after the display transform.
    std::span<const TextureHint> textures{}; // Optional prefetch hints for a streaming geometry library.

    // Resolve selected texture layers before rendering this camera group.
    // Blocking. Explicit shutter exposures do this at the first sample.
    bool waitForTextures{};

    // Keep presenting without creating new timing requests. Useful for
    // sampling selected frames or draining earlier output measurements.
    bool skipPresentTiming{};
    // Optional game UI after all camera layers and before display capture.
    // The presentation and command data are borrowed for this call only.
    const ui::Presentation* canvas{};
    // Vertical span in meters. Zero uses perspective.
    float orthographicHeight{};

    float nearClip = CameraProjection{}.nearClip, farClip = CameraProjection{}.farClip, aspectRatio{};
    // Final presentation region (x,y,width,height). Pick coordinates are
    // local to this region. UI and camera layers use the entire output.
    glm::vec4 viewport{0,0,1,1};
    // Borrowed for submission. The current age is a fixed simulation tick,
    // independent of jitter, shutter samples and the number of cameras.
    std::span<const ParticleSource> particles{};
    float cameraAspect(float outputAspect) const { return outputAspect*viewport.z/viewport.w; }
    float imageHalfHeight(float outputAspect) const {
        const float h=orthographicHeight>0 ? .5f*orthographicHeight : std::tan(.5f*verticalFovRadians);
        const float aspect=cameraAspect(outputAspect);
        return aspectRatio>aspect ? h*(aspectRatio/aspect) : h;
    }
    CameraPose camera() const {
        return {eye,target,verticalFovRadians,up,{nearClip,farClip,orthographicHeight,aspectRatio}};
    }
    void setCamera(const CameraPose& pose) {
        eye = pose.eye;
        target = pose.target;
        verticalFovRadians = pose.verticalFovRadians;
        up = pose.up;
        nearClip = pose.projection.nearClip;
        farClip = pose.projection.farClip;
        orthographicHeight = pose.projection.orthographicHeight;
        aspectRatio = pose.projection.aspectRatio;
    }
};

// Submit in order. A zero target draws to the primary image and must be last.
// Earlier camera textures can be used as layers in later views.
struct CameraRender {
    ViewportHandle target{};
    View view;
    const char* capture{};
};

// Optional synchronous readback of the final composite from renderViews.
// Supply either a full BGRA buffer or a borrowed mapping, as for renderDisplay.
struct DisplayReadback {
    std::span<uint32_t> pixels{};
    DisplayExposure* exposure{};
    std::span<const uint32_t>* mapped{};
};

// Automatic prefers a GPU count per batch. Fixed keeps one command per
// candidate. Direct is the unculled reference and hardware fallback.
enum class DrawMode { Automatic, Fixed, Direct };
enum class AntiAliasing { Automatic, Off, Temporal };
enum class PresentMode { Fifo, Mailbox, Immediate };
enum class RayQuality : uint32_t { Balanced = 1, High = 2, Ultra = 4 };
// Volume requires a suitable device. PreferVolume falls back to the
// automatic choice when the volume shaders or storage are unavailable.
enum class GlobalIllumination { Automatic, Environment, SurfaceCache, Volume, PreferVolume };
enum class RayMode { Automatic, Off, Hardware, Software };
enum class GatherMode { Automatic, Fragment, Grouped };
enum class RenderPath { Automatic, Forward, Visibility, GBuffer };
// Values are part of the DeferredCamera shader interface.
enum class DebugView : uint32_t {
    Lit, Base, Normal, Surface, Velocity, Depth, TriangleIds,
    Ambient, RawAmbient, Edges, HiZ, History, DirectLight, Photometry,
    SunVisibility, RayDistance, RayNormal, LampLight,
    CacheCoverage, CacheAlbedo, CacheDirect, CacheIndirect, CacheRadiance,
    DiffuseGI, Reflections, LightHistory, LightVariance, FilteredSun,
    InScattering, Transmittance, RayCoordinates, RayIdentity, CasterCoordinates,
    SkyRadiance, SkyIrradiance, SkyReflection, CloudShadow, Furnace, Reciprocity, SheetFurnace, SheetReciprocity, EmitterChart, GlassChart, PaneHit, RayBudget,
    LeafFurnace, LeafReciprocity, LeafOptics, SunReference, NearEmitterChart,
    Wireframe // analytic edge coverage in the visibility buffer
};

enum class AmbientMode { Off, Spatial, Temporal };

struct PathSettings {
    uint32_t samplesPerFrame = 1;
    uint32_t bounces = 6;
    uint32_t seed = 0;
    uint32_t firstSample = 0; // Scrambled sequence offset, independent of history size.
};

struct PassTiming {
    std::string_view name;
    double milliseconds;
};

// Invoked on the render thread after a frame fence signals. The span and
// pass names are valid only for the duration of the callback.
using TimingCallback = std::function<void(std::span<const PassTiming>)>;

// Expensive resources that can change when entering another level. Values
// such as the fog density and the shutter fraction still belong to View.
struct RenderEffects {
    bool atmosphere{}, clouds{}, volumetrics{};
    bool metering{}, localExposure{}, depthOfField{}, motionBlur{};
    bool operator==(const RenderEffects&) const = default;
};

struct RendererOptions {
    bool validate = false;
    bool multisample = true;
    bool profile = false;
    bool reuseTargets = true; // Allow disjoint transient images to share allocations within a frame.
    PresentMode present = PresentMode::Fifo; // Other modes fall back to FIFO on unsupported surfaces.
    DrawMode drawMode = DrawMode::Automatic;
    RenderPath path = RenderPath::Automatic;
    DebugView debug = DebugView::Lit;
    AmbientMode ambient = AmbientMode::Temporal;
    float ambientRadius = 0.6f; // meters
    bool colorChart = false;
    RayMode rays = RayMode::Automatic;
    GatherMode gather = GatherMode::Automatic;
    GlobalIllumination gi = GlobalIllumination::Automatic;
    bool denoise = true;
    AntiAliasing antialiasing = AntiAliasing::Automatic;
    float renderScale = 1; // 0.5..1. Automatic AA uses native resolution when temporal AA is unavailable.
    RayQuality quality = RayQuality::High;
    bool adaptiveSampling = true; // Balanced and High filtered GI. Ultra always samples independently.
    bool adaptiveCuts = false; // High and warm Balanced filtered GI. Allocate cut rays by surface support.
    uint32_t surfaceBudgetMiB = 512; // Per-instance GI records, including both radiance buffers.
    bool gpuSkinning = true; // Compute when supported. Software hierarchies refit CPU poses.
    bool localSurfaceUpdates = true; // Restrict direct recapture after a rigid instance edit.
    bool adaptiveBounces = true; // Adapt fixed bounces and weak secondary lighting in deformable scenes.
    bool pathTrace = false;
    bool volumetrics = false; // Provision the real-time fog grid, then vary View::fog per frame.
    bool atmosphere = false; // Compute a physical environment from Daylight instead of the imported HDR.
    bool clouds = false; // Provision the weather field and solar transmittance map.
    bool motionBlur = false; // Reserve the raster shutter passes. Path sampling is independent.
    bool depthOfField = false; // Provision real-time finite aperture reconstruction.
    bool optics = true;
    bool localExposure = false; // Provision the bilateral luminance grid for Lens::localExposure.
    bool metering = false; // Provision GPU auto-exposure. View::meter.manual bypasses it per frame.
    std::filesystem::path pipelineCacheDirectory; // Optional local storage, scoped to this application.
    bool captureLens = false; // EXR after the lens, before the display transform.
    PathSettings reference{};
    TimingCallback onTimings{}; // GPU timestamps without command verification or verbose logging.
    uint32_t rasterLightSamples{}; // 0 selects adaptive projection. 1..512 force a raster triangle reference.
    uint32_t pipelineWorkers{}; // 0 selects up to six threads, 1 builds startup pipelines serially.
    uint64_t allocationLimit{}; // Bytes across all allocator heaps. Zero disables the application limit.
    uint8_t viewportCapacity{}; // Additional cameras. Reserve frame slots, allocate images on demand.
    std::function<void(ViewportHandle,std::span<const PassTiming>)> onViewportTimings{};
    bool textureFeedback = true; // Refine streaming demand with visible UV footprints on the visibility path.
    bool diagnostics = false; // Request optional device fault reports and queue checkpoints.
    bool presentTiming = false; // Request asynchronous window presentation feedback when supported.
    // An embedded host can live beside a shared runtime such as dotnet.
    // Supply its own absolute application folder for Assets/Display.clut.
    std::filesystem::path applicationDirectory;
    // Keep the original sky available and the fog shader ready for level
    // changes. Allocate the weather and optical targets only when selected.
    bool liveEffects = false;
    // Serialize the primary offscreen view's transient images across frame
    // slots to save memory. Requires reuseTargets. Histories and outputs
    // remain distinct. Windowed rendering keeps independent slots.
    bool shareFrameScratch = false;
    std::string applicationName; // UTF-8 Vulkan diagnostics. Defaults to the window title, then the engine name.
    // Reserve descriptor space but allocate camera slots only on demand.
    // Useful when the active camera count varies across game levels.
    bool lazyViewports{};
    // Developer opt-in. The driver's statistics flag can affect both
    // compilation and cache hits. Keep it off for timing measurements.
    bool pipelineStatistics{};
    RenderEffects effects() const {
        return {atmosphere,clouds,volumetrics,metering,localExposure,depthOfField,motionBlur};
    }
    void setEffects(RenderEffects next) {
        atmosphere=next.atmosphere;
        clouds=next.clouds;
        volumetrics=next.volumetrics;
        metering=next.metering;
        localExposure=next.localExposure;
        depthOfField=next.depthOfField;
        motionBlur=next.motionBlur;
    }
};

// Snapshot in bytes. Allocator totals cover this Renderer, including
// resources outside the render graph. Driver estimates include other
// allocations in the process and may change independently of this frame.
struct HeapMemory {
    uint64_t capacity{}, allocated{}, reserved{};
    uint32_t allocations{}, blocks{};
    bool deviceLocal{};
    uint64_t usage{}, budget{}; // Valid only when MemoryStats::driverBudget.
};

struct AttachmentMemory {
    std::string name;
    uint64_t bytes{}; // Required image storage across all frame slots (may overlap another target).
    uint32_t images{};
    bool history{}, shared{};
};

// Distinct allocator-owned buffers associated with frame preparation.
// A shared tracing snapshot is attributed to its first referencing slot.
// Names index views and slots from zero, where view zero is the primary.
struct FrameBufferMemory {
    std::string name;
    uint64_t bytes{};
    bool operator==(const FrameBufferMemory&) const = default;
};

// Primary raster extent and renderer-wide allocation counters. Matches
// MemoryStats without querying driver budgets or enumerating attachments.
struct MemorySummary {
    uint32_t rasterWidth{}, rasterHeight{};
    uint64_t allocatedBytes{}, transientBytes{};
};

struct MemoryStats {
    uint32_t width{}, height{}, rasterWidth{}, rasterHeight{};
    bool driverBudget{};
    uint64_t transientBytes{}; // Physical bytes after sharing non-overlapping temporary targets.
    uint64_t rayQueueBytes{}; // Gather scratch across all viewports, separate from attachment storage.
    std::vector<HeapMemory> heaps;
    std::vector<AttachmentMemory> attachments;
    uint64_t allocationLimit{};
    uint64_t frameLeases{}; // Display pipeline references held until confirmed GPU completion.
    uint64_t allocatedBytes() const {
        uint64_t bytes = 0;
        for (const auto& heap : heaps) bytes += heap.allocated;
        return bytes;
    }
};

// The application limit is checked before a new resource allocation.
// It is distinct from a Vulkan driver or host allocation failure.
struct AllocationLimitExceeded : std::runtime_error {
    uint64_t active, requested, limit;
    AllocationLimitExceeded(const char* operation, uint64_t used, uint64_t bytes, uint64_t maximum);
};

struct VulkanMemoryError : std::runtime_error {
    bool deviceMemory;
    VulkanMemoryError(const std::string& message, bool device) : std::runtime_error(message), deviceMemory(device) {}
};

// Terminal for this renderer. what() may contain device, queue and fault
// information. Destroy the renderer before creating another on this window.
struct DeviceLost : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class Submission { None, Direct, FixedIndirect, CountedIndirect };

// The raster settings selected for this renderer after resolving Auto.
// Presentation feedback is independent of pass timestamps. All zero
// timestamps mean "unavailable". Compare only the same stage, surface
// revision and time domain. Stage clocks can have different origins.
struct PresentTiming {
    uint64_t submissionId{}, surfaceRevision{}, timeDomainId{};
    uint64_t queueEndNs{}, dequeuedNs{}, firstPixelOutNs{}, firstPixelVisibleNs{};
};

struct PresentationInfo {
    bool active{}, queueEnd{}, dequeued{}, firstPixelOut{}, firstPixelVisible{};
    uint32_t pending{};
    // Zero means unknown. UINT64_MAX for refreshIntervalNs indicates
    // variable refresh with refreshDurationNs as the minimum period.
    uint64_t refreshDurationNs{}, refreshIntervalNs{};
};

// These describe the provisioned pipeline even during path tracing.
// The per-frame submission may still fall back for an oversized draw list.
struct RendererInfo {
    uint64_t geometryRevision{}; // Includes resident texture replacements that can alter cutout picks.
    uint64_t surfaceRevision{}, targetRevision{}; // Counts swapchains and frame target sets created.
    uint64_t surfaceReconnects{}; // Successful native surface replacements, excluding ordinary resizes.
    bool pickingAvailable{}, bcTextures{};
    std::string device;
    RenderPath path{};
    RayMode rays{};
    AmbientMode ambient{};
    Submission submission{};
    std::optional<GatherMode> gather; // Present for filtered surface GI.
    uint32_t samples{}, colorBits{}, maxTextureSide{}, maxTextureLayers{};
    uint64_t maxStorageBytes{}, maxLightSources{};
    uint32_t rasterLightSamples{};
    float renderScale{};
    bool temporalAA{}, surfaceCache{}, pathTracingAvailable{}, pathTracingActive{};
    bool timestamps{}, memoryBudget{}, offscreen{};
    uint32_t viewportCapacity{}, activeViewports{};
    std::string applicationName; // Reported to the driver when the instance was created.
    float requestedRenderScale{}; // Before capability fallback. renderScale above is the effective scale.
    std::string driver, faultReports; // Driver name/info and active Vulkan fault extension, or "off".
    uint32_t vendorId{}, deviceId{}, driverVersion{};
    bool diagnosticCheckpoints{};
    uint64_t checkpointCount{}; // Markers recorded since device creation.
    PresentationInfo presentation{};
    bool sunShadowMap{}; // Depth map allocated for raster or custom visibility.
    bool voxelLighting{};
};

// Consecutive host intervals in milliseconds. Populated when profile or
// onTimings is enabled. A queue operation may wait for GPU/WSI progress.
struct HostTimings {
    double setup{}, wait{}, results{}, pose{}, scene{}, surfaces{}, rays{}, indirect{};
    double acquire{}, record{}, submit{}, commit{}, present{}, capture{};
    // Subset of capture for an in-memory display. Excludes GPU wait and query resolution.
    double displayCopy{};
};

struct SceneStats {
    uint64_t submissionId{}; // Starts at 1. Rejected views do not consume an ID.
    uint32_t viewPhase{}; // Temporal sequence within this uninterrupted camera view.
    uint32_t instanceUploads{};
    uint32_t materialUploads{};
    bool shadowRendered{}; // A depth map was rasterized on this submission.
    bool voxelLightingUpdated{};
    bool voxelLightingPropagated{}; // Bounced light reused the previous world-space field.
    uint32_t geometryBuilds{};
    uint32_t pickDraws{};
    bool raySceneBuilt{};
    uint32_t pathSamples{};
    uint32_t surfaceTexels{}, surfaceIteration{}, surfaceCapacity{};
    uint64_t surfaceDemand{};
    uint32_t capturedTexels{}; // Scheduled, before per-receiver light tests
    bool capturedSurfaces{}, partialCapture{};
    uint32_t poseVertices{}, geometryRefits{}, skinnedVertices{};
    uint64_t poseUploadBytes{};
    bool reusedOccluders{}, solarVisibilityOnly{};
    uint32_t lampRays{}, movingReceivers{}; // Maximum lamp paths per moving receiver side.
    bool adaptiveLamps{}; // Weak local sources may use half the maximum every fourth frame.
    uint32_t fixedBouncePeriod{1}; // During vertex-only motion, 1 means every frame.
    uint32_t relitLights{}; // Mobile sources updated without restarting surface GI
    uint32_t reusedLightCount{}; // Leading fixed local lights whose irradiance was reused
    bool receiverLightCulling{}; // GPU rejects receivers outside the old and new light volumes
    bool settledLighting{};
    bool presentationTimed{}; // The window submission requested a presentation report.
    bool sharedTransport{}; // Gathered the same GI solution as an earlier camera this tick.
    Submission submission{};
    HostTimings host;
    uint32_t rayInstanceUploads{}; // Hardware TLAS input records written on this submission.
};

// Version 1 replaces cosmic.display with a fullscreen fragment shader.
// The renderer copies the SPIR-V. See Documentation/Renderer.md for the ABI.
struct DisplayPass {
    std::string_view name;
    std::span<const uint32_t> fragment;
    uint32_t version = 1;
};

// A headless primary target. No SDL video initialization, swapchain or
// presentation queue is required. Sizes are output pixels.
struct OffscreenTarget {
    uint32_t width{}, height{};
};

// An optional window must outlive the renderer. Geometry and shader data are consumed at construction.
class Renderer {
public:
    Renderer(SDL_Window& window, Geometry geometry, ShaderPair shaders, RendererOptions options = {});
    Renderer(OffscreenTarget output, Geometry geometry, ShaderPair shaders, RendererOptions options = {});
    ~Renderer();
    // Blocking level-load boundary. Stages geometry, textures, lighting data and
    // pipelines on this device before releasing the old set. A rejected candidate
    // leaves the current scene and view history intact. Call between frames.
    void replaceGeometry(Geometry geometry, ShaderPair shaders);
    // Apply the incoming world's allocation limit during staging. Failure
    // restores the previous limit along with its live geometry.
    void replaceGeometry(Geometry geometry, ShaderPair shaders, uint64_t allocationLimit);
    // Test the identity used to bind a RenderScene before committing a
    // pending change. The caller retains the key across resource uploads.
    bool usesGeometry(const GeometryKey& library) const noexcept;
    // Between frames. Replace strictly increasing layers of a named,
    // non-streaming library in one queue submission. Input spans can be
    // released on return. A second upload may wait for the previous one.
    // Instance handles survive. Each camera starts a fresh history.
    void replaceTextureLayers(const GeometryKey& library, std::span<const TexturePatch> patches);
    // A pixel-size change requests a surface check. Duplicate notifications
    // at a stable extent preserve the swapchain and temporal history.
    void resize();
    // Windowed only. Renew the native Vulkan surface on the next render
    // using the same SDL window. Repeated requests coalesce. The renderer
    // already requests renewal automatically on VK_ERROR_SURFACE_LOST_KHR.
    void recreateSurface();
    // Headless renderer only. A changed size takes effect on the next render.
    void resize(OffscreenTarget output);
    // Wait for GPU work and pass timestamps. Presentation can finish later.
    void waitIdle();
    // Poll on the render thread between frames. Unread records expire on
    // swapchain replacement. When full, the queue stops requesting reports
    // until the application reads them. Zero is also valid when unsupported.
    uint32_t readPresentationTimings(std::span<PresentTiming> output);
    // On the render thread, between frames. Applies when primary viewport
    // timestamps are resolved. Pass an empty callback to stop collecting.
    void setTimingCallback(TimingCallback callback);
    // Call between frames on the render thread. A rejected pass leaves the old one active.
    void setDisplayPass(DisplayPass pass);
    void resetDisplayPass();
    // Windowed renderer only. Actual mode after a successful frame.
    PresentMode presentMode() const;
    bool usesSurfaceCache() const;
    SurfacePlan surfacePlan() const noexcept;
    bool canPathTrace() const;
    // A background-only world has no acceleration structures. Lit
    // cameras keep their request for the next populated world while
    // canPathTrace() and active pipeline information report false.
    void setPathTracing(bool enabled);
    // Set between frames. Applies on the next raster submission. A new
    // input extent or a native/upscaled switch restarts this view's history
    // and may block for target allocation. The output size stays fixed.
    void setRenderScale(float scale);
    // Change the lighting budget between frames. Preserve geometry and
    // restart temporal history. Live fog, motion and defocus can require
    // new targets. Returns false if a full host rebuild is required.
    bool trySetQuality(RayQuality quality);
    // Requires liveEffects and a textured, lit viewport. Returns false if
    // unchanged. A switch keeps geometry, cameras and the presentation
    // surface, drains in-flight draws and restarts camera histories.
    bool setEffects(RenderEffects effects);
    // Replaces ambient lighting, reflections and the ray sampler together.
    // The override follows geometry without its own sky. Null restores the
    // uniform dome. No source pixels are retained after this call.
    void setEnvironment(const Environment* source);
    // Installs an immutable linear frame pass on each camera, before the
    // display conversion and UI. Each camera maintains independent history.
    // Null restores the built-in display path. Copies the supplied program.
    void setFrameProgram(const FrameProgram* source);

    // Independent render-to-texture cameras on this device. These share
    // geometry, materials and pipelines with the window. A standalone
    // renderViewport advances the scene once, even with no visible window.
    ViewportHandle createViewport(uint32_t width, uint32_t height);
    void resizeViewport(ViewportHandle viewport, uint32_t width, uint32_t height);
    void destroyViewport(ViewportHandle viewport);
    ViewportInfo viewportInfo(ViewportHandle viewport) const;
    SceneStats sceneStats(ViewportHandle viewport) const;
    void setPathTracing(ViewportHandle viewport, bool enabled);
    void setRenderScale(ViewportHandle viewport, float scale);
    bool renderViewport(ViewportHandle viewport, const View& view, RenderScene& scene,
                        const char* capture = nullptr);

    // One world update, several cameras. Each view retains its own
    // exposure, jitter, temporal reconstruction and reference samples.
    bool renderViews(RenderScene& scene, std::span<const CameraRender> cameras, DisplayReadback display = {});

    // Reserve the initial primary view's render targets and scene buffers
    // before submitting any frames. No presentation, capture or history
    // advance. An optional filename selects the readback format only.
    // For fixed texture libraries without overlays, picks or shutter slices.
    // A minimized window can return false. Later changes can require more.
    bool reserveFrames(const View& view, RenderScene& scene, const char* capture = nullptr);
    // Procedural geometry uses draws. Textured geometry uses an editable RenderScene.
    // A .exr path exports the linear RGB input to the display pass. Other
    // paths save the presented frame as a PNG.
    // Returns false if the surface is unavailable or needs rebuilding. A capture is synchronous.
    bool render(const View& view, std::span<const Draw> draws, const char* capture = nullptr);
    bool render(const View& view, RenderScene& scene, const char* capture = nullptr);
    // Advance a primary offscreen camera without publishing its display.
    // Includes exposure adaptation, scene submission and all view histories.
    // Submit a normal render for the last sample, including picks, layers
    // and any canvas. A reference is exportable only after publication.
    void accumulate(const View& view, RenderScene& scene);
    // Synchronous display readback for an embedded editor. Offscreen
    // primary only. Supply exactly width * height packed 0xAARRGGBB pixels,
    // top row first. The destination is borrowed only for this call.
    // Optional exposure uses the same fence as the pixels.
    void renderDisplay(const View& view, RenderScene& scene, std::span<uint32_t> output,
                       DisplayExposure* exposure = nullptr);
    // Same frame and packing as renderDisplay. The renderer owns the
    // storage. Finish reading before the next rendering, capture, target
    // change or destruction. Copy with renderDisplay for longer lifetimes.
    std::span<const uint32_t> renderMappedDisplay(const View& view, RenderScene& scene,
                                                  DisplayExposure* exposure = nullptr);
    // Call once after a mapped display to keep its BGRA rows readable
    // through one more draw at this extent. The next reservation,
    // reconfiguration, export or shutdown ends the extended lifetime.
    // If unavailable, finish reading before starting another draw.
    bool retainMappedDisplay();
    // Synchronous, unjittered surface inspection. The last render must
    // have published the offscreen primary using this unchanged scene.
    // Preserves the image, temporal histories and queued pick results.
    PickResult pickDisplay(const PickRequest& request, RenderScene& scene);
    // Save the last published offscreen primary reference before display
    // optics and camera-space particles. This does not submit a new sample
    // or change camera history. Use normal EXR capture to include particles.
    void saveReferenceEXR(const char* filename);
    RendererInfo info() const;
    SceneStats sceneStats() const;
    // Poll between frames without waiting. Results retain the scene, library
    // and generation from submission. Check RenderScene::contains before use.
    // Drain in submission order. A full queue rejects further pick requests.
    static constexpr unsigned maxPendingPicks = 64;
    std::optional<PickResult> pollPick();
    // Query between frames on the render thread. Does not wait for GPU completion.
    MemorySummary memorySummary() const;
    MemoryStats memoryStats() const;
    std::vector<FrameBufferMemory> frameBuffers() const;
    TextureStats textureStats() const;
    bool textureResident(uint32_t layer) const; // True only at full resolution.
    TextureDetail textureDetail(uint32_t layer) const;
    void retryTextures(); // Allow another read of layers whose source raised an error.
    // Refuse new allocations exceeding this many active bytes. Existing
    // allocations stay alive, including the old library during replacement.
    // Zero disables the limit. Call between frames on the render thread.
    void setAllocationLimit(uint64_t bytes);
    static unsigned validationErrors();

private:
    friend class RendererRestartPlan;
    friend class content::LevelView;
    GeometryProgress prepareGeometry(Geometry geometry, ShaderPair shaders, bool analysed, uint64_t budget);
    void discardGeometry() noexcept;
    void installGeometry(Geometry geometry, ShaderPair shaders, bool prepared);
    void configureEffects(RenderEffects next, RayQuality quality);
    struct Graphics;
    struct Impl;
    std::unique_ptr<Graphics> graphics;
    std::unique_ptr<Impl> impl;
};

} // namespace cosmic
