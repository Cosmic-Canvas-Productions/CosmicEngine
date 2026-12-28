#pragma once

#include "AmbientOcclusion.hpp"
#include "LightingFilter.hpp"
#include "Volumetrics.hpp"
#include "Optics.hpp"
#include "Defocus.hpp"
#include "MotionBlur.hpp"
#include <Renderer/RenderGraph.hpp>
#include <array>
#include <span>

namespace cosmic::vk {

inline constexpr VkFormat decalAgeFormat = VK_FORMAT_R8_UNORM;
inline constexpr VkFormat visibilityFormat = VK_FORMAT_R32G32_UINT;
inline constexpr std::array gbufferFormats{
    // Resolve, raster and lighting share linear albedo. A normalized
    // target would clamp authored gains before either lighting pass.
    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
    VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32A32_UINT
};
// Every pair of half-floats is stored as one integer. The large
// attachments are only needed for nonstandard optical layers.
inline constexpr auto opticalFormats=[] {
    auto result=gbufferFormats;
    result[5]=result[6]=VK_FORMAT_R32G32B32A32_UINT;
    return result;
}();
constexpr std::span<const VkFormat> materialFormats(bool clearcoat,bool opticalLayers=false) {
    if (opticalLayers) return opticalFormats;
    return std::span(gbufferFormats).first(clearcoat ? 7u : 6u);
}
inline constexpr auto readOnlyDepth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

struct Targets {
    bool paired{};
    std::vector<VkPipelineStageFlags2> priorStages;
    Image hdr, depth, msaa, ids, resolved, effect, scaleState, texture, decalAge, backdrop;
    Image particleLayer,particleScene;
    VolumeTargets volume;
    OpticalTargets optics;
    DefocusTargets defocus;
    MotionTargets motion;
    const Image& sceneSource() const { return volume.composite.handle ? volume.composite : hdr; }
    const Image& cameraSource() const { return resolved.handle ? resolved : sceneSource(); }
    const Image& pinholeSource() const { return particleScene.handle ? particleScene : cameraSource(); }
    const Image& focusSource() const { return defocus.result.handle ? defocus.result : pinholeSource(); }
    const Image& linearSource() const { return motion.result.handle ? motion.result : focusSource(); }
    const Image& displaySource() const { return optics.result().handle ? optics.result() : linearSource(); }
    AmbientTargets ao;
    LightTargets light;
    std::array<Image, gbufferFormats.size()> gbuffer;
};

struct FrameFeatures {
    bool rays{}, pathTrace{}, cache{}, filterLighting{}, splitLighting{}, temporalAA{}, upscale{};
    uint32_t volumeTile{};
    bool optics{}, captureLens{}, meter{}, software{}, atmosphere{}, defocus{}, motion{};
    RayQuality quality = RayQuality::High;
    bool deformation{}, grouped{}, localExposure{}, picking{}, offscreen{}, sharedTransport{}, textureFeedback{}, textureStreaming{}, decalHistory{};
    bool voxelLighting{}, frameEffect{}, particles{}, clearcoat{}, opticalLayers{}, surfaceLookup{};
};

// Compile once per combination of enabled passes. No swapchain handles,
// frame-specific allocations or draw spans are retained by a plan.
class TargetBatch;
struct Scope;
class FrameGraph {
public:
    enum class Command { UploadPose, Atmosphere, Shadow, Voxelize, VoxelLighting, RayScene, TracePaths,
                         SurfaceCapture, MediumTransport, SurfaceLookup, SurfaceTransport, Cull,
                         Scene, Visibility, Resolve, TextureFeedback, GBuffer, DepthPyramid, Horizons,
                         Spatial, Temporal, Gather, DirectLight, ReprojectLight, Blur1, Blur2, Blur4, Blur8,
                         Lighting, FogBounds, Scatter, Integrate, ApplyFog, DecalHistory, Antialias,
                         ParticleMotion, ParticleDraw, ParticleResolve, PupilBounds, PupilNear, PupilFar, PupilResolve,
                         MotionBounds, MotionDilate, MotionResolve, Inspect, Pick, CopyPick, CaptureLinear,
                         ResetMeter, Meter, Adapt, ExposureGrid, Optical, FrameEffect, Display, Capture, TextureUpload, Finish };
    enum class Capture { None, Display, Linear };
    // Traced keeps the deferred passes. Absent is a reference or
    // untextured frame and must occupy a different cached plan.
    // Relight keeps the depth map and the cells but recomputes irradiance.
    enum class Sun { Absent, Build, Cached, Refresh, Relight, Traced };
    enum class Visibility { Direct, Indirect, Inspect };
    struct External {
        VkBuffer pixels, commands, readback;
        VkBuffer surfaces{}, radiance{}, previousRadiance{}, medium{};
        VkBuffer histogram{}, exposure{}, previousExposure{}, sky{}, pickReadback{};
        VkImage pickIds{}, pickDepth{};
        VkBuffer textureFeedback{};
        VkBuffer voxels{}, sprites{};
    };

    FrameGraph(Sun sun, bool msaa, Capture capture, Visibility visibility = Visibility::Direct,
               RenderPath path = RenderPath::Forward, AmbientMode ambient = AmbientMode::Off,
               FrameFeatures features = {});
    bool particles() const { return withParticles; }
    bool indirect() const { return visibilityMode != Visibility::Direct; }
    bool inspect() const { return visibilityMode == Visibility::Inspect; }
    // Both history slots enter the graph already in sampled layout.
    // The grouped classifier and gather also read diffuse and geometry.
    rg::Access lightHistoryAccess(size_t channel) const {
        return grouped && (channel == 0 || channel == 3) ? rg::Access::ShaderSample : rg::Access::Sampled;
    }
    const rg::Plan& plan() const { return schedule; }
    Command command(const rg::Step& step) const { return commands[step.pass]; }
    uint32_t gridIndex(const rg::Step& step) const { return uint32_t(step.pass - firstGrid); }
    uint32_t opticalIndex(const rg::Step& step) const { return uint32_t(step.pass - firstOptical); }
    void allocate(Device& device, VkExtent2D raster, VkExtent2D output, std::array<Targets*,2> frames,
                  std::vector<VmaAllocation>& blocks, bool reuse, bool serial) const;
    void beginScratch(VkCommandBuffer cmd, const Targets& targets) const;
    bool prepareStorage(Targets& targets) const;
    // Shared allocations are charged once by the viewport that owns them.
    uint64_t targetMemory(VmaAllocator allocator, const Targets& targets, MemoryStats* details) const;
    void synchronize(VkCommandBuffer cmd, const rg::Step& step, const Targets& targets,
                     VkImage shadow, VkImage output, External bindings) const;

private:
    enum class Slot {
                      RawDiffuse, RawSpecular, RawDirect,
                      LightDiffuse, LightSpecular, LightDirect, LightGuide,
                      PriorDiffuse, PriorSpecular, PriorDirect, PriorGuide,
                      FilterDiffuse, FilterSpecular, FilterDirect,
                      Hdr, Resolved, PriorResolved, ScaleState, PriorState, Depth, Msaa, Shadow, Output, Pixels, Commands, VisibilityReadback,
                      RayWorld, PreviousReference, Surfaces, Radiance, PreviousRadiance, Voxels, Ids, Base, Normal, Surface,
                      Velocity, Emission, Reflectance, Clearcoat, OpticalLayers, DecalAge, Pyramid, RawAO, SpatialAO, PreviousAO, HistoryAO,
                      Histogram, Exposure, PreviousExposure, Sky, Medium, PreviousScattering, Scattering, Integrated, Fogged,
                      PupilRanges, NearBlur, FarBlur, Defocused, MotionTiles, MotionArea, MotionResult,
                      PickIds, PickDepth, PickReadback, TextureFeedback, GridBuild, GridHorizontal, GridVertical,
                      ParticleBuffer, ParticleLayer, ParticleScene,
                      PriorEffect, Effect, LensFirst, LensLast = LensFirst + OpticalTargets::passes - 1, Count };
    void describe(TargetBatch& device, VkExtent2D raster, VkExtent2D output, Targets& targets,
                  bool reuse, size_t start) const;
    static size_t channel(Slot slot) { return size_t(slot) - size_t(Slot::Base); }
    static const Image& attachment(Slot slot, const Targets& targets);
    bool deferred, reference, denoise, taa, upscale, computeReference;
    Scope resourceScope(size_t index, rg::Access access) const;
    bool defocus, motion, grouped, effect, withParticles, withOpticalLayers;
    RayQuality quality;
    uint32_t volumeTile;
    size_t firstGrid = rg::unused, firstOptical = rg::unused;
    AmbientMode aoMode;
    Visibility visibilityMode;
    std::vector<Slot> slots;
    std::vector<Command> commands;
    rg::Plan schedule;
};

struct Scope {
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
    VkImageLayout layout;
};
Scope scope(rg::Access access);

} // namespace cosmic::vk
