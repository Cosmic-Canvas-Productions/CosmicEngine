#pragma once

#include "AmbientOcclusion.hpp"
#include "LightingFilter.hpp"
#include "Volumetrics.hpp"
#include "Optics.hpp"
#include "Defocus.hpp"
#include "MotionBlur.hpp"
#include <Renderer/RenderGraph.hpp>
#include <array>

namespace cosmic::vk {

inline constexpr VkFormat decalAgeFormat = VK_FORMAT_R8_UNORM;
inline constexpr VkFormat visibilityFormat = VK_FORMAT_R32G32_UINT;
inline constexpr std::array gbufferFormats{
    VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT
};
inline constexpr auto readOnlyDepth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

struct Targets {
    bool paired{};
    std::vector<VkPipelineStageFlags2> priorStages;
    Image hdr, depth, msaa, ids, resolved, scaleState, texture, decalAge;
    VolumeTargets volume;
    OpticalTargets optics;
    DefocusTargets defocus;
    MotionTargets motion;
    const Image& sceneSource() const { return volume.composite.handle ? volume.composite : hdr; }
    const Image& pinholeSource() const { return resolved.handle ? resolved : sceneSource(); }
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
    bool voxelLighting{};
};

// Compile once per combination of enabled passes. No swapchain handles,
// frame-specific allocations or draw spans are retained by a plan.
class TargetBatch;
struct Scope;
class FrameGraph {
public:
    enum class Command { UploadPose, Atmosphere, Shadow, Voxelize, VoxelLighting, RayScene, TracePaths, SurfaceCapture, MediumTransport, SurfaceTransport, Cull,
                         Scene, Visibility, Resolve, TextureFeedback, GBuffer, DepthPyramid, Horizons,
                         Spatial, Temporal, Gather, DirectLight, ReprojectLight, Blur1, Blur2, Blur4, Blur8,
                         Lighting, FogBounds, Scatter, Integrate, ApplyFog, DecalHistory, Antialias, PupilBounds, PupilNear, PupilFar, PupilResolve,
                         MotionBounds, MotionDilate, MotionResolve, Inspect, Pick, CopyPick, CaptureLinear,
                         ResetMeter, Meter, Adapt, ExposureGrid, Optical, Display, Capture, TextureUpload, Finish };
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
        VkBuffer voxels{};
    };

    FrameGraph(Sun sun, bool msaa, Capture capture, Visibility visibility = Visibility::Direct,
               RenderPath path = RenderPath::Forward, AmbientMode ambient = AmbientMode::Off,
               FrameFeatures features = {});
    bool indirect() const { return visibilityMode != Visibility::Direct; }
    bool inspect() const { return visibilityMode == Visibility::Inspect; }
    const rg::Plan& plan() const { return schedule; }
    Command command(const rg::Step& step) const { return commands[step.pass]; }
    uint32_t gridIndex(const rg::Step& step) const { return uint32_t(step.pass - firstGrid); }
    uint32_t opticalIndex(const rg::Step& step) const { return uint32_t(step.pass - firstOptical); }
    void allocate(Device& device, VkExtent2D raster, VkExtent2D output, std::array<Targets*,2> frames,
                  std::vector<VmaAllocation>& blocks, bool reuse, bool serial) const;
    void beginScratch(VkCommandBuffer cmd, const Targets& targets) const;
    bool prepareStorage(Targets& targets) const;
    void appendMemory(VmaAllocator allocator, const Targets& targets, MemoryStats& result) const;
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
                      Velocity, DecalAge, Pyramid, RawAO, SpatialAO, PreviousAO, HistoryAO,
                      Histogram, Exposure, PreviousExposure, Sky, Medium, PreviousScattering, Scattering, Integrated, Fogged,
                      PupilRanges, NearBlur, FarBlur, Defocused, MotionTiles, MotionArea, MotionResult,
                      PickIds, PickDepth, PickReadback, TextureFeedback, GridBuild, GridHorizontal, GridVertical,
                      LensFirst, LensLast = LensFirst + OpticalTargets::passes - 1, Count };
    void describe(TargetBatch& device, VkExtent2D raster, VkExtent2D output, Targets& targets,
                  bool reuse, size_t start) const;
    static size_t channel(Slot slot) { return size_t(slot) - size_t(Slot::Base); }
    static const Image& attachment(Slot slot, const Targets& targets);
    bool deferred, reference, denoise, taa, upscale, computeReference;
    Scope resourceScope(size_t index, rg::Access access) const;
    bool defocus, motion, grouped;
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
