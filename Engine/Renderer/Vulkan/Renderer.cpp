#include <Renderer/Renderer.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/Standard/Programs.hpp>
#include <Core/Paths.hpp>
#include <Core/FailureJournal.hpp>
#include <Renderer/RendererRestart.hpp>
#include "Device.hpp"
#include "GeometryUpload.hpp"
#include "CanvasPass.hpp"
#include "ParticlePass.hpp"
#include "Presentation.hpp"
#include "PipelineBatch.hpp"
#include <Renderer/OpenEXR.hpp>
#include "Deferred.hpp"
#include "CameraPrimitives.hpp"
#include "Selection.hpp"
#include "DeformationStream.hpp"
#include "FrameGraph.hpp"
#include "OverlayBands.hpp"
#include "FrameEffect.hpp"
#include "PassProfiler.hpp"
#include "HeapStats.hpp"
#include "Picking.hpp"
#include "CameraPasses.hpp"
#include "Materials.hpp"
#include "NativeTextures.hpp"
#include "VoxelLighting.hpp"
#include "TextureFeedback.hpp"
#include "DecalHistory.hpp"
#include "RayScene.hpp"
#include "PathTracer.hpp"
#include "SurfaceCache.hpp"
#include "TemporalAA.hpp"
#include "Fullscreen.hpp"
#include "SceneBuffers.hpp"
#include "Indirect.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <type_traits>
#include <unordered_set>

#include "fullscreenVS.h"
#include "viewportPS.h"
#include "compositePS.h"
#include "deferredCompositePS.h"
#include "inspectPS.h"
#include "visibilityVS.h"
#include "pulledVisibilityVS.h"
#include "cutoutVisibilityVS.h"
#include "pulledCutoutVisibilityVS.h"
#include "cutoutVisibilityPS.h"
#include "visibilityPS.h"

namespace cosmic {
using vk::check;
using Capture = vk::FrameGraph::Capture;

namespace {
using vk::TransmissionLayer;
using vk::transmissionLayer;

VkPresentModeKHR vulkanMode(PresentMode mode) {
    switch (mode) {
    case PresentMode::Fifo: return VK_PRESENT_MODE_FIFO_KHR;
    case PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
    case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    throw std::invalid_argument("Invalid presentation mode");
}

std::string_view modeName(PresentMode mode) {
    switch (mode) {
    case PresentMode::Fifo: return "fifo";
    case PresentMode::Mailbox: return "mailbox";
    case PresentMode::Immediate: return "immediate";
    }
    throw std::invalid_argument("Invalid presentation mode");
}

std::vector<uint32_t> readDisplayTables(const std::filesystem::path& application) {
    namespace fs = std::filesystem;
    auto folder = application;
    if (folder.empty()) {
        const char* base = SDL_GetBasePath();
        if (!base) throw std::runtime_error(SDL_GetError());
        folder = pathFromUtf8(base);
    } else if (!folder.is_absolute()) throw std::invalid_argument("Application directory must be absolute");
    constexpr std::array<uint32_t, 4> expected{0x314c4443, 97, 2, 0}; // CDL1
    for (const auto& dir : {folder, folder / ".."}) {
        const auto path = dir / "Assets" / "Display.clut";
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            if (!application.empty()) break;
            continue;
        }
        std::array<uint32_t, 4> header{};
        std::vector<uint32_t> data(2 * 97 * 97 * 97);
        if (!input.read(reinterpret_cast<char*>(header.data()), sizeof(header)) || header != expected ||
            fs::file_size(path) != sizeof(header) + 4 * data.size() ||
            !input.read(reinterpret_cast<char*>(data.data()), 4 * data.size()))
            throw std::runtime_error("Invalid Assets/Display.clut");
        return data;
    }
    throw std::runtime_error("Missing Assets/Display.clut");
}

struct DisplayPipeline {
    VkDevice gpu{};
    VkPipeline handle{};
    std::string name;
    std::vector<uint32_t> shader;

    DisplayPipeline() = default;
    DisplayPipeline(const DisplayPipeline&) = delete;
    ~DisplayPipeline() { if (handle) vkDestroyPipeline(gpu, handle, nullptr); }
};

struct LayerConstants {
    glm::vec2 extent;
    float border;
    uint32_t manualGamma;
    glm::vec3 color;
    uint32_t unused;
};
static_assert(sizeof(LayerConstants) == 32 && offsetof(LayerConstants,color) == 16);

struct LayerDraw {
    VkDescriptorSet set{};
    VkRect2D rect{};
    LayerConstants constants{};
};

VkRect2D layerRectangle(const ViewportLayer& layer, VkExtent2D extent) {
    const auto end = layer.origin+layer.size;
    if (!(layer.origin.x >= 0 && layer.origin.y >= 0 && layer.size.x > 0 && layer.size.y > 0 &&
          end.x <= 1 && end.y <= 1 && layer.border >= 0 && std::isfinite(layer.border) &&
          glm::all(glm::greaterThanEqual(layer.color,glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(layer.color,glm::vec3(1)))))
        throw std::invalid_argument("Invalid viewport layer rectangle or border");
    // Before the first swapchain the destination size can still be unknown.
    if (!extent.width || !extent.height) return {};
    const glm::vec2 pixels(extent.width,extent.height);
    const glm::ivec2 lo(glm::round(layer.origin*pixels)), hi(glm::round(end*pixels));
    const auto size = hi-lo;
    if (!(size.x > 2*layer.border && size.y > 2*layer.border))
        throw std::invalid_argument("Viewport layer has no visible pixels");
    return {{lo.x,lo.y},{uint32_t(size.x),uint32_t(size.y)}};
}

VkRect2D displayRectangle(const View& view, VkExtent2D extent) {
    return layerRectangle({{},glm::vec2(view.viewport),{view.viewport.z,view.viewport.w}},extent);
}

struct Frame {
    uint32_t effectIndex{};
    bool outputReady{}, sharedTransport{};
    VkRect2D displayArea{};
    VkDescriptorSet published{};
    std::vector<LayerDraw> layers;
    vk::CanvasFrame canvas;
    vk::ParticleFrame particles;
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence completed{};
    uint64_t submission{};
    VkSemaphore acquired{};
    vk::Targets targets;
    vk::SceneBuffers sceneData;
    vk::VoxelLighting::Plan voxelPlan;
    vk::Buffer textureUpload;
    vk::TextureFeedback::Frame feedback;
    vk::DecalHistory::Regions decals;
    std::vector<uint32_t> panes;
    vk::IndirectFrame indirect;
    vk::DeferredFrame deferred;
    vk::PoseFrame pose;
    vk::Picking::Frame pick;
    vk::RayFrame rays;
    vk::SurfaceFrame surfaces;
    glm::mat4 camera{1};
    vk::PassProfiler profiler;
    // Keep replaced pipelines alive through this submission's fence.
    std::shared_ptr<DisplayPipeline> display;
    VkDescriptorSet sampledColor{}, resolveColor{};
    vk::ExposureMotion sweep{};
    vk::CameraBindings cameraPasses;
    float gain = 1;
    uint32_t stationary{}, phase{}, overlayRegion{};
    bool sceneMotion{}, textureAges{};
    float solarTravel{};
};

// Fenced resources and camera history belong to one destination. The
// geometry library, world-space transport, pipelines and device are shared.
struct ViewportState {
    ViewportHandle handle{};
    bool offscreen{};
    VkExtent2D requested{};
    TimingCallback timings;
    std::array<Frame, 2> frames{};
    // Blocks can back transient images in either slot of this viewport.
    std::vector<VmaAllocation> transientBlocks;
    vk::Buffer gatherWork;
    size_t nextFrame{};
    VkExtent2D extent{}, rasterSize{};
    const vk::FrameGraph* targetPlan{};
    mutable std::optional<uint64_t> cachedTransientBytes;
    uint64_t targetRevision{};
    bool targetReference{}, reference{}, requestedReference{}, targetUpscale{};
    // Image layouts survive a quality change even when past samples
    // become unusable. Initialize the two slots once per allocation.
    bool historyReady{};
    float renderScale = 1, requestedScale = 1;

    void setTargetPlan(const vk::FrameGraph* plan) {
        // A compatible plan can change attachment use without reallocating.
        targetPlan = plan;
        cachedTransientBytes.reset();
    }

    uint64_t targetMemory(VmaAllocator allocator, MemoryStats* details = nullptr) const {
        if (!targetPlan) return 0;
        if (!details && cachedTransientBytes) return *cachedTransientBytes;
        uint64_t bytes = 0;
        for (auto block : transientBlocks) {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(allocator,block,&info);
            bytes += info.size;
        }
        for (const auto& frame : frames)
            bytes += targetPlan->targetMemory(allocator,frame.targets,details);
        if (!details) cachedTransientBytes = bytes;
        return bytes;
    }

    void requestScale(float value, bool temporal, AntiAliasing mode) {
        renderScale = vk::rasterScale(value,temporal,mode);
        requestedScale = value;
    }

    bool upscale() const { return !reference && renderScale < 1.f; }
    float scale() const { return reference ? 1.f : renderScale; }
    bool matchesTargets() const {
        if (!targetPlan || targetReference != reference || targetUpscale != upscale()) return false;
        if (offscreen && (requested.width != extent.width || requested.height != extent.height)) return false;
        const auto next = vk::TemporalAA::rasterSize(extent,scale());
        return rasterSize.width == next.width && rasterSize.height == next.height;
    }
    uint32_t phase{};
    glm::mat4 previousCamera{1}, previousProjection{1};
    CameraPose previousPose{};
    glm::vec4 previousViewport{0,0,1,1};
    float previousExposure{};
    uint64_t previousScene{}, previousWorldRevision{}, previousTextures{};
    LightState previousIllumination;
    Fog previousFog{};
    vk::PathHistory path;
    streaming::Feedback demand;
    streaming::TextureHistory textureHistory;
    SceneStats stats;
};

std::atomic_uint64_t nextViewport{1};

// The first raster camera advances world-space lighting. Later cameras
// consume that exact solution. Previous transforms remain unchanged until
// the last submitted camera, including the case of a lost window surface.
struct CameraBatch {
    RenderScene& world;
    bool submitted{}, moved{}, transported{}, volumeReady{};
    uint32_t iteration{};
    SceneStats transport;
    ViewportState* uploadTarget{};
    ~CameraBatch() { if (submitted) world.submitted(); }
};

bool sameLighting(const Lighting& a, const Lighting& b) {
    auto equal = [](auto x, auto y) {
        return x.size() == y.size() && (x.data() == y.data() || std::ranges::equal(x,y));
    };
    return a.sunLux == b.sunLux && a.skyLux == b.skyLux && a.emissionScale == b.emissionScale &&
           a.daylight == b.daylight && a.film == b.film && equal(a.points,b.points) && equal(a.triangles,b.triangles) &&
           equal(a.emitterPaint,b.emitterPaint);
}

struct FrameDelivery {
    const char* capture{};
    std::span<uint32_t> outputPixels{};
    DisplayExposure* outputExposure{};
    std::span<const uint32_t>* mapped{};
    bool historyOnly{};
    std::optional<size_t> reserveSlot{};
};

struct BackBuffer {
    VkImage image{};
    VkImageView view{};
    VkSemaphore rendered{};
};

struct ObjectConstants {
    glm::mat4 viewProjection;
    glm::vec4 rotation;
    glm::vec4 translationScale;
    glm::vec4 eyeTime;
    glm::vec4 material;
};
static_assert(sizeof(ObjectConstants) == 128);

struct SceneViewConstants {
    glm::mat4 viewProjection;
    glm::vec4 eyeTime;
};
static_assert(sizeof(SceneViewConstants) == 80);

struct DisplayConstants {
    glm::vec2 texel;
    uint32_t manualGamma;
    float tanHalfFov;
    ToneMap toneMap;
    uint32_t chart;
    float scale,aspect,farClip;
};
static_assert(sizeof(DisplayConstants) == 36 && offsetof(DisplayConstants, manualGamma) == 8 &&
              offsetof(DisplayConstants, tanHalfFov) == 12);
constexpr auto shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

constexpr auto colorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto sampledLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

VkFormat offscreenFormat(VkPhysicalDevice gpu) {
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    for (auto format : {VK_FORMAT_B8G8R8A8_SRGB,VK_FORMAT_R8G8B8A8_SRGB,
                        VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM}) {
        VkImageFormatProperties props{};
        const auto result = vkGetPhysicalDeviceImageFormatProperties(gpu,format,VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL,usage,0,&props);
        if (result == VK_ERROR_FORMAT_NOT_SUPPORTED) continue;
        check(result,"Choose offscreen display format");
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(gpu,format,&features);
        if ((props.sampleCounts & VK_SAMPLE_COUNT_1_BIT) &&
            (features.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
            return format;
    }
    throw std::runtime_error("Need an RGBA8 or BGRA8 renderable, filterable texture");
}

VkSurfaceFormatKHR chooseFormat(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
    auto formats = vk::enumerate<VkSurfaceFormatKHR>([&](uint32_t* n, VkSurfaceFormatKHR* out) {
        return vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, n, out);
    });
    for (auto wanted : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB,
                        VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM})
        for (auto item : formats)
            if (item.format == wanted && item.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                return item;
    throw std::runtime_error("Need an RGBA8 or BGRA8 sRGB-compatible surface");
}

Submission submissionMode(visibility::Mode mode) {
    if (mode == visibility::Mode::Count) return Submission::CountedIndirect;
    if (mode == visibility::Mode::Fixed) return Submission::FixedIndirect;
    return Submission::Direct;
}
} // namespace

struct Renderer::Graphics {
    vk::Device device;
    RendererOptions requested;
    vk::RenderProfile startup;
    vk::PickStream picks;
    // The display transform is immutable for this device. Both libraries
    // can reference it while replaceGeometry stages the next set of views.
    vk::Buffer tables;
    std::weak_ptr<vk::LightingMaps> uniform;
    std::shared_ptr<vk::LightingMaps> panorama;
    std::shared_ptr<const FrameProgram> program;
    ~Graphics() { device.destroy(tables); }
};

struct Renderer::Impl {
    explicit Impl(Graphics& owner) : graphics(owner), device(owner.device) {}
    Graphics& graphics;
    ViewportState primary;
    // An empty world can display its sky and cameras without a tracing
    // backend. Keep the requested integrator across library exchanges.
    bool deferReference{};
    void requestReference(ViewportState& view,bool enabled) {
        const bool active=enabled && !deferReference;
        if (active) pathTracer.ensure(device,sceneLayout);
        view.requestedReference=enabled;
        view.reference=active;
    }
    std::vector<std::unique_ptr<ViewportState>> viewports;
    unsigned reservedSlots{};
    uint32_t frameCount{};
    std::unique_ptr<vk::FrameEffect> effect;
    ViewportState& reserveViewport();
    uint64_t serial{};
    uint64_t sampledSession{}, sampledMode{}, sampledSerial{};
    ViewportState& lookup(ViewportHandle id) const;
    VkExtent2D checkedExtent(uint32_t width, uint32_t height) const;
    const TimingCallback& timings(const ViewportState& vp) const { return &vp == &primary ? onTimings : vp.timings; }
    void releaseView(ViewportState& vp);
    void destroyView(ViewportState& vp);
    vk::Device& device;
    GeometryKey library;
    // One candidate owned by the active binding. It retains only device
    // objects and a library key between calls.
    std::unique_ptr<Impl> preparing;
    // At most one previous binding. Its fence covers the last submission
    // that can access its pipelines, descriptor sets and frame storage.
    std::unique_ptr<Impl> retiring;
    VkFence retirement{};
    bool retired{};
    struct Origin {
        // Ordinary resizes change attachment storage, not the library,
        // pipeline formats or the device that owns a pending transfer.
        uint64_t geometry{}, reconnects{}, limit{};
        float scale{};
        VkFormat format{};
        bool reference{}, secondaryReference{}, custom{}, invalid{};
        bool operator==(const Origin&) const = default;
    } origin;
    bool secondaryReferenceRequested() const noexcept {
        return std::ranges::any_of(viewports,[](const auto& vp) {
            return vp->handle && vp->requestedReference;
        });
    }
    Origin preparationOrigin() const noexcept {
        return {geometryRevision,surfaceReconnects,device.allocationLimit,primary.requestedScale,format,
                primary.requestedReference,secondaryReferenceRequested(),customDisplay,presentation.invalid};
    }
    vk::RenderProfile preparedProfile{};
    std::unique_ptr<vk::GeometryUpload> libraryUpload;
    bool speculative{}, initialized{}, stagedTargets{};
    void finishUploads();
    void invalidatePreparedTargets();
    void prepareTargets(const Impl& current);
    uint64_t geometryRevision = 1;
    bool customDisplay{}, pendingPresent{};
    vk::Materials materials{device};
    vk::VoxelLighting voxels{device};
    MaterialCheck materialCheck{};
    VkDevice gpu{};
    SDL_Window* window{};
    vk::Buffer vertices, indices, pixels;
    vk::Buffer sparePixels;
    VkDeviceSize spareCapacity{};
    bool canRetain{}, retentionFailed{};
    std::vector<uint32_t> convertedDisplay; // Only for mapped reads of RGBA targets.
    vk::DeformationStream poses;
    vk::Picking picking;
    vk::TextureFeedback feedback;
    bool supportsPicking{};
    VkDeviceSize pixelCapacity{};
    bool colorChart{};
    uint32_t indexCount{};
    VkDeviceSize rasterVertexBytes{};
    VkDescriptorSetLayout sampledLayoutHandle{}, sceneDataLayout{};
    VkDescriptorPool descriptors{};
    VkSampler sampler{};
    VkPipelineLayout sceneLayout{}, postLayout{};
    // Indexed by the number of source vertices per primitive minus one.
    // Compile point and line pipelines only for models that contain them.
    using DrawPrograms=std::array<VkPipeline,3>;
    DrawPrograms scene{}, cutoutVisibility{}, blended{};
    std::array<DrawPrograms,3> transmission{};
    bool combineTransmission{}, dualTransmission{};
    VkPipeline resolve{}, lighting{};
    std::vector<TransmissionLayer> transmissionLayers;
    struct PendingOverlay {
        std::vector<uint32_t> vertex,fragment;
        uint64_t checkedScene{};
    };
    std::optional<PendingOverlay> pendingOverlay;
    vk::DecalHistory decalHistory;
    VkDescriptorSetLayout deferredLayout{};
    RenderPath path{};
    DebugView debug{};
    vk::AmbientOcclusion ao;
    vk::RayScene tracing;
    vk::PathTracer pathTracer;
    vk::CameraPrimitives cameraPrimitives;
    vk::SurfaceCache cache;
    SurfacePlan surfacePreparation{};
    vk::LightingFilter filter;
    vk::TemporalAA temporal;
    bool motionVectors{};
    vk::CameraPasses effects;
    bool captureLens{};
    RayQuality quality{};
    bool adaptiveSampling{}, adaptiveCuts{};
    bool captureFloat(const ViewportState& vp) const { return (vp.reference && !captureLens && !vp.targetPlan->particles()) || device.cameraFormat == vk::referenceFormat; }
    bool trace{};
    bool software{};
    bool drawStreams{};
    bool forwardOcclusion{};
    std::shared_ptr<DisplayPipeline> post;
    VkPipeline layerPipeline{};
    vk::CanvasPass canvas;
    std::unique_ptr<vk::ParticlePass> particles;
    vk::IndirectPipeline culling;
    static constexpr size_t sunModes = size_t(vk::FrameGraph::Sun::Traced) + 1;
    std::array<std::unique_ptr<vk::FrameGraph>, 32 * 3 * sunModes * 3> graphs;
    uint64_t checkedScene{}, checkedTopology{};
    uint64_t shadowScene{}, shadowRevision{}, voxelTopology{};
    glm::mat4 shadowProjection{1};
    glm::vec3 shadowDirection{};
    glm::vec4 shadowRegion{}, voxelRegion{};
    bool profile{}, reuseTargets{};
    TimingCallback onTimings;
    VkSwapchainKHR swapchain{};
    PresentMode requestedMode{}, activeMode{};
    std::vector<BackBuffer> outputs;
    VkFormat format{};
    vk::Presentation presentation;
    vk::PresentationClock presentClock;
    uint64_t surfaceRevision{}, surfaceReconnects{};
    bool canCapture{};

    ~Impl();
    // Missing worker analysis can decline a speculative binding before
    // any static GPU writes. Normal activation may compute its own.
    bool init(SDL_Window* host, VkExtent2D output, Geometry geometry, ShaderPair shaders, RendererOptions options,
              VkFormat inheritedFormat = VK_FORMAT_UNDEFINED, vk::GeometryUpload* staging = nullptr);
    void initFrame(Frame& frame, bool offscreen = false);
    bool published(const ViewportState& vp) const {
        // A layer from a superseded library must be rendered again before
        // composition. Leave outputReady intact for image layout tracking.
        return vp.matchesTargets() && vp.frames[1-vp.nextFrame].outputReady &&
               (materials.stream || vp.previousTextures == geometryRevision);
    }
    void prepareLayers(const ViewportState& vp, Frame& frame, const View& view) const;
    void resolveResults(const TimingCallback* inherited = nullptr);
    bool markRetirement();
    void collectRetirement();
    uint64_t frameLeases() const noexcept;
    void releaseTargets(ViewportState& vp);
    void releaseSurface();
    bool refreshSurface();
    void bindTargets(ViewportState& vp, Frame& frame);
    void allocateTargets(ViewportState& vp, const vk::FrameGraph& compiled);
    void drawScene(const ViewportState& vp, Frame& frame, const View& view, std::span<const Draw> draws,
                   const RenderScene* world, bool indirect, vk::FrameGraph::Command pass, vk::PassProfiler* detail);
    void resetDisplayPass(VkFormat target);
    vk::FrameGraph& graph(const ViewportState& vp, Capture capture, vk::FrameGraph::Sun sun, vk::FrameGraph::Visibility visibility,
                          bool pick = false, bool shared = false, bool sprites = false);
    void setDisplayPass(DisplayPass pass, VkFormat target);
    void composite(const ViewportState& vp, Frame& frame, const BackBuffer& output, const View& view,bool timed);
    void record(ViewportState& vp, Frame& frame, const BackBuffer& output, const View& view,
                std::span<const Draw> draws, const RenderScene* world, const vk::FrameGraph& compiled,
                const streaming::TextureQueue::Chunk& upload, bool timed, bool historyOnly);
    void save(const ViewportState& vp, const char* filename, Capture type, const View& view, const Frame& frame);
    void validate(const ViewportState& vp, const View& view, std::span<const Draw> draws,
                  const RenderScene* world, size_t priorPicks = 0) const;
    bool render(ViewportState& vp, const View& view, std::span<const Draw> draws,
                RenderScene* world, FrameDelivery delivery, CameraBatch* batch = nullptr);
};

bool Renderer::Impl::init(SDL_Window* host, VkExtent2D output, Geometry geometry, ShaderPair shaders,
                          RendererOptions options, VkFormat inheritedFormat, vk::GeometryUpload* staging) {
    trace::Span setup(trace::Kind::RendererSetup);
    const auto drawIndices=geometry.indices.size();
    if (geometry.backgroundOnly) {
        if (!geometry.vertices.empty() || drawIndices || geometry.deformation || geometry.surfaces ||
            !geometry.rayPrimitives.empty() || !geometry.vertexColors.empty() ||
            !geometry.vertexColorRanges.empty() || !geometry.tangentRanges.empty() ||
            !geometry.vertexTangents.empty() || !geometry.uvRanges.empty() ||
            !geometry.additionalUV.empty() || !geometry.library)
            throw std::invalid_argument("Background-only bindings cannot contain mesh resources");
        // Vulkan descriptors must reference nonempty ranges even when no
        // mesh is drawn. Reserve one element per binding, with no triangle
        // and a logical index count of zero throughout validation.
        static const std::array<Vertex,1> vertex{};
        static constexpr std::array<uint32_t,1> index{};
        static constexpr std::array<uint8_t,4> neutral{255,255,255,255};
        geometry.vertices=vertex;
        geometry.indices=index;
        // A projected light uses the ordinary image table even without
        // geometry. Supply neutral descriptors only for a textureless world.
        if (!geometry.textures && !geometry.nativeTextures && geometry.baseColor.rgba.empty() &&
            geometry.surface.rgba.empty() && geometry.lighting.rgba.empty()) {
            geometry.baseColor={1,neutral};
            geometry.surface={1,neutral};
        }
    } else if (geometry.vertices.empty() || geometry.indices.empty() || geometry.indices.size() > UINT32_MAX ||
               std::ranges::max(geometry.indices) >= geometry.vertices.size())
        throw std::invalid_argument("Invalid indexed geometry");
    if (shaders.vertex.empty() || shaders.fragment.empty())
        throw std::invalid_argument("Geometry requires a vertex and fragment program");
    library = geometry.library;
    poses.init(geometry);
    if (poses && geometry.baseColor.rgba.empty())
        throw std::invalid_argument("Deformation streams require a material scene");
    window = host;
    primary.offscreen = !window;
    const bool requestRays = options.rays != RayMode::Off && options.rays != RayMode::Software &&
                             options.path != RenderPath::Forward &&
                             !shaders.rays.lighting.empty() && !shaders.rays.overlay.empty();
    if (!device.handle) {
        trace::Span startupStage(trace::Kind::RenderStage,0,"device");
        device.init(host,requestRays,geometry,shaders,options);
        device.allocationLimit = options.allocationLimit;
        device.pipelines.init(device.handle,device.gpu,options.pipelineCacheDirectory,options.profile || bool(options.onTimings));
        graphics.startup = device;
    }
    if (!window) primary.requested = checkedExtent(output.width,output.height);
    primary.requestedReference=options.pathTrace;
    if (geometry.backgroundOnly) {
        // Keep the requested device features available for a later world.
        // This binding has no ray acceleration structures or surface cache.
        deferReference=options.debug==DebugView::Lit && options.path!=RenderPath::Forward && options.rays!=RayMode::Off;
        if (deferReference) options.pathTrace=false;
        options.rays=RayMode::Off;
        options.gi=GlobalIllumination::Environment;
        options.gather=GatherMode::Automatic;
    }
    device.opaqueQueries = geometry.opaqueQueries && requestRays;
    device.nativeTextures = bool(geometry.nativeTextures);
    device.pullRasterUVs=shaders.pullRasterUVs;
    if (device.pullRasterUVs) {
        rasterVertexBytes=geometry.vertices.size_bytes();
        if (rasterVertexBytes>device.maxStorageRange || geometry.indices.size_bytes()>device.maxStorageRange)
            throw std::invalid_argument("Raster UV geometry exceeds the GPU storage buffer range");
    }
    // Material image usage is immutable for a geometry binding. Specialize
    // out absent channels even in nested visibility and reflection rays.
    vk::NativeMaterialFeatures features;
    if (geometry.nativeTextures)
        for (const auto& layer:geometry.nativeTextures->layers) features.include(layer);
    device.nativeMaps = features.maps;
    device.additionalMaterialFeatures=features.additional;
    if (geometry.nativeTextures) device.additionalMaterialFeatures|=vk::floatTextureFeatures(*geometry.nativeTextures);
    device.clearcoatMaterials=features.clearcoat;
    device.opticalLayers=geometry.usesOpticalLayers();
    device.transmissiveMaterials = geometry.transmissiveMaterials;
    if (geometry.transmissiveMaterials) {
        if (!geometry.nativeTextures)
            throw std::invalid_argument("Transmission requires the native material directory");
        for (const auto& layer:geometry.nativeTextures->layers)
            transmissionLayers.push_back(transmissionLayer(layer));
    }
    device.extendedMaterials = geometry.extendedMaterials || device.nativeTextures;
    device.vertexTints = !geometry.vertexColors.empty();
    device.attributeFlags = (geometry.vertexTangents.empty() ? 0u : 16u) |
                            (geometry.additionalUV.empty() ? 0u : 32u) |
                            (geometry.alphaTests ? 64u : 0u) | (geometry.singleSided ? 128u : 0u);
    if (geometry.nativeTextures && std::ranges::any_of(geometry.nativeTextures->images,&NativeTextures::Image::wide))
        device.attributeFlags |= 1u<<22;
    device.streamTextures = geometry.textures ? (geometry.textures->halfBudgetBytes ? 2u : 1u) : 0u;
    if (device.streamTextures == 2 && !shaders.halfTextures)
        throw std::invalid_argument("Intermediate texture detail requires a compatible shader pack");
    if (device.streamTextures && (!shaders.streamTextures || !shaders.validateMaterials || geometry.baseColor.rgba.empty()))
        throw std::invalid_argument("Texture streaming needs a compatible material pipeline and resident mip tails");
    device.localLights = geometry.localLights;
    device.angularEmitters = geometry.angularEmitters && geometry.localLights != LocalLights::Spheres;
    device.rasterLightSamples = options.rasterLightSamples;
    device.thinSheets = geometry.thinSheets || (device.nativeMaps&((MaterialOptics::sheenBit|
                        MaterialOptics::diffuseBit)<<15))!=0 || options.debug == DebugView::SheetFurnace ||
                        options.debug == DebugView::SheetReciprocity || options.debug == DebugView::LeafFurnace ||
                        options.debug == DebugView::LeafReciprocity || options.debug == DebugView::LeafOptics;
    gpu = device.handle;
    path = options.path = vk::choosePath(device.gpu,device.depthFormat,device.primitiveId,geometry,shaders,options);
    debug = options.debug;
    const bool deferred = path != RenderPath::Forward;
    const bool ids = path == RenderPath::Visibility;
    const bool inspectCache = debug >= DebugView::CacheCoverage && debug <= DebugView::CacheRadiance;
    const bool inspectFilter = (debug >= DebugView::DiffuseGI && debug <= DebugView::FilteredSun) ||
                               debug == DebugView::RayBudget || debug == DebugView::SunReference;
    const bool requiresRays = inspectCache || inspectFilter || debug == DebugView::RayDistance ||
                              debug == DebugView::RayNormal || debug == DebugView::RayCoordinates ||
                              debug == DebugView::RayIdentity || debug == DebugView::CasterCoordinates ||
                              debug == DebugView::PaneHit;
    const bool fogDebug = debug == DebugView::InScattering || debug == DebugView::Transmittance;
    const bool usesLighting = debug == DebugView::Lit || fogDebug || debug == DebugView::DirectLight ||
                              debug == DebugView::SunVisibility || debug == DebugView::LampLight;
    // A secondary camera can be the only tracing user when a menu first
    // enters a world. Automatic mode must provision software rays for it
    // on devices without ray queries.
    const bool needsTracing = requiresRays || options.pathTrace || options.gi == GlobalIllumination::SurfaceCache ||
                              (!geometry.backgroundOnly && (graphics.requested.pathTrace || origin.secondaryReference));
    const bool hardware = requestRays && bool(device.rays) && deferred && vk::traceStorage(device.limits,geometry,false);
    software = options.rays == RayMode::Software ||
               (options.rays == RayMode::Automatic && !hardware && needsTracing);
    if (software) shaders.rays = shaders.software;
    const uint32_t minimumBuffers = software ? 13 : 11;
    const bool supportsBackend = software ? device.indirect.compute && bool(geometry.softwareGeometry) &&
                                            !shaders.rays.lighting.empty() && !shaders.rays.overlay.empty()
                                          : hardware;
    constexpr uint32_t rayImages = vk::Device::materialImages+vk::Device::visibilityImages+1;
    const bool canTrace = supportsBackend && deferred && vk::traceStorage(device.limits,geometry,software);
    if (software && !canTrace)
        throw std::runtime_error("Software tracing requires a deferred scene, triangle trees, compute and storage buffers");
    if ((options.rays == RayMode::Hardware || requiresRays || options.pathTrace) && !canTrace)
        throw std::runtime_error("Hardware tracing requires a deferred scene with Vulkan ray queries");
    trace = !geometry.backgroundOnly && canTrace && (requiresRays || usesLighting);
    if (options.rasterLightSamples > 512 || (options.rasterLightSamples && trace))
        throw std::invalid_argument("Fixed mesh-light quadrature requires raster lighting and 1 to 512 samples");
    const bool hasAtlas = geometry.surfaces && !geometry.surfaces->words.empty() &&
        geometry.surfaces->words.size() <= device.maxStorageRange / sizeof(uint32_t);
    const bool canCache = trace &&
        !shaders.rays.surfaceCapture.empty() && !shaders.rays.surfaceUpdate.empty() && !shaders.rays.cacheLighting.empty() &&
        device.limits.maxPerStageDescriptorStorageBuffers >= minimumBuffers + 6 &&
        device.limits.maxDescriptorSetStorageBuffers >= minimumBuffers + 6;
    const bool wantCache = inspectCache || inspectFilter || ((debug == DebugView::Lit || fogDebug) && options.gi == GlobalIllumination::SurfaceCache);
    if (wantCache && (!canCache || !hasAtlas))
        throw std::invalid_argument("Surface GI requires a tracing backend and a cooked surface atlas");
    const bool canFilter = canCache && device.limits.maxPerStageDescriptorSampledImages >= rayImages + vk::LightingFilter::bindingCount &&
        device.limits.maxDescriptorSetSampledImages >= rayImages + vk::LightingFilter::bindingCount &&
        !shaders.rays.gather.empty() && !shaders.rays.cacheOverlay.empty() && !shaders.rays.filteredLighting.empty();
    // Software tracing is also available for real-time GI on request.
    // Avoid dispatching millions of secondary rays by default on a fallback GPU.
    const bool litTarget = debug == DebugView::Lit || fogDebug;
    const bool preferVolume = options.gi == GlobalIllumination::PreferVolume;
    const bool autoGI = options.gi == GlobalIllumination::Automatic || preferVolume;
    const bool rayVolume = !shaders.rays.voxelLighting.empty() && !shaders.rays.voxelOverlay.empty() &&
        device.limits.maxPerStageDescriptorStorageBuffers >= minimumBuffers+1 &&
        device.limits.maxDescriptorSetStorageBuffers >= minimumBuffers+1;
    const bool canVolume = litTarget && !shaders.shadowVertex.empty() && (!trace || rayVolume) &&
        vk::VoxelLighting::supported(device,geometry,shaders.voxels);
    // A later level may carry usable charts even if this one does not.
    // The worker needs the device's plan before its geometry is available.
    const bool preferCache = wantCache || (!software && litTarget && autoGI && canFilter && !(preferVolume && canVolume));
    surfacePreparation = preferCache ? SurfacePlan{device.maxStorageRange,options.localSurfaceUpdates,
                                                    shaders.rays.indexedLayers} : SurfacePlan{};
    const bool useCache = preferCache && hasAtlas;
    const bool textured = !shaders.shadowVertex.empty();
    const bool uniform=textured && !geometry.environment;
    auto sharedSky=uniform ? (graphics.panorama ? graphics.panorama : graphics.uniform.lock()) : nullptr;
    if (sharedSky && trace && !sharedSky->distribution.handle) sharedSky.reset();
    if (staging && useCache) {
        const auto& prepared=geometry.preparedSurface;
        if (!prepared || !prepared->matches(geometry,surfacePreparation)) return false;
    }
    quality = options.quality;
    if (quality != RayQuality::Balanced && quality != RayQuality::High && quality != RayQuality::Ultra)
        throw std::invalid_argument("Invalid ray sample budget");
    const bool filterLight = inspectFilter || (useCache && !inspectCache && options.denoise);
    if (filterLight && !canFilter) throw std::invalid_argument("Lighting reconstruction needs sufficient texture bindings");
    const bool grouped = filterLight && !software && options.gather != GatherMode::Fragment &&
                         vk::RayQueue::supported(device,shaders.rays,minimumBuffers+6);
    if (!grouped && options.gather == GatherMode::Grouped)
        throw std::invalid_argument("Grouped gather needs filtered hardware GI, compute shaders and storage images");
    drawStreams = ids || trace || (deferred && poses);
    poses.selectSkin(device,options.gpuSkinning && !(software && trace),shaders);
    if (trace) std::cout << (software ? "Tracing: software BVH (hardware RT disabled)\n" : "Tracing: Vulkan ray queries\n");
    forwardOcclusion = !deferred && options.ambient != AmbientMode::Off;
    if (!deferred || (debug >= DebugView::Photometry && !inspectFilter) || (debug >= DebugView::Base && debug <= DebugView::TriangleIds))
        options.ambient = AmbientMode::Off;
    if (debug == DebugView::RawAmbient || debug == DebugView::Edges || debug == DebugView::HiZ)
        options.ambient = AmbientMode::Spatial;
    if (debug == DebugView::History && options.ambient != AmbientMode::Temporal)
        throw std::invalid_argument("History inspection requires temporal GTAO");
    if (!(options.ambientRadius > 0 && options.ambientRadius <= 150))
        throw std::invalid_argument("AO radius must be positive and within the camera range");
    if (deferred) device.samples = VK_SAMPLE_COUNT_1_BIT;
    if (!shaders.shadowVertex.empty() && debug == DebugView::Lit) device.selectCameraFormat();
    std::cout << "Renderer: " << (ids ? "visibility" : deferred ? "G-buffer" : "forward")
              << " | " << device.samples << "x samples | camera " << (device.cameraFormat == vk::referenceFormat ? "FP32" : "FP16") << '\n';
    profile = options.profile;
    reuseTargets = options.reuseTargets;
    requestedMode = options.present;
    onTimings = std::move(options.onTimings);
    if ((profile || onTimings) && !device.timestampBits)
        std::cout << "GPU timestamps unavailable on this queue\n";
    colorChart = options.colorChart;
    {
        const auto data = [&] {
            if (graphics.tables.handle) return std::vector<uint32_t>{};
            trace::Span read(trace::Kind::RenderStage,0,"displayTables");
            auto words = readDisplayTables(options.applicationDirectory);
            read.value(words.size()*sizeof(uint32_t));
            return words;
        }();
        const VkBufferUsageFlags input = trace && !software ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0;
        const vk::Device::StaticUpload streams[] = {
            poses.stream(vertices,geometry.vertices,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | input),
            {indices, std::as_bytes(geometry.indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT | input},
            {graphics.tables, std::as_bytes(std::span(data)), 0}
        };
        {
            trace::Span upload(trace::Kind::RenderStage,streams[0].bytes.size()+streams[1].bytes.size()+
                               streams[2].bytes.size(),"staticUpload");
            if (staging) {
                staging->buffer(streams[0],[](const Geometry& input) { return std::as_bytes(input.vertices); });
                staging->buffer(streams[1],[](const Geometry& input) { return std::as_bytes(input.indices); });
                if (!data.empty()) throw std::logic_error("A prepared library needs the existing display transform");
            } else device.uploadStatic(std::span(streams).first(data.empty() ? 2 : 3));
        }
        vk::traceBuffer(device,vertices,"vertices");
        vk::traceBuffer(device,indices,"indices");
        if (!data.empty()) vk::traceBuffer(device,graphics.tables,"displayTables");
    }
    indexCount = static_cast<uint32_t>(drawIndices);

    VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(device.gpu, device.cameraFormat, &formatProperties);
    if (formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
        sample.minFilter = sample.magFilter = VK_FILTER_LINEAR;
    sample.addressModeU = sample.addressModeV = sample.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(gpu, &sample, nullptr, &sampler), "Create HDR sampler");
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layoutInfo.bindingCount = 2;
    layoutInfo.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(gpu, &layoutInfo, nullptr, &sampledLayoutHandle), "Create texture layout");

    const auto count = uint32_t(primary.frames.size())*(1u+options.viewportCapacity);
    // The fallback is temporary. Incoming assets are borrowed only during
    // the current call, including CPU sampling-distribution construction.
    std::optional<Environment> fallback;
    if (uniform && !sharedSky) geometry.environment=&fallback.emplace(Environment::uniform());
    if (textured) culling.init(device, options);
    const bool allNative = geometry.textures && geometry.textures->compactNative && geometry.nativeTextures &&
        std::ranges::all_of(geometry.nativeTextures->layers,[](const auto& layer) { return layer.active; });
    const bool sampleTextures = ids && options.textureFeedback && geometry.textures && !allNative &&
        (geometry.textures->colorSide > geometry.baseColor.size || geometry.textures->surfaceSide > geometry.surface.size) &&
        vk::TextureFeedback::supported(device);
    const uint32_t storageCount = 1u + (textured ? 4u : 0u) + (device.pullRasterUVs ? 2u : 0u) +
                                  (culling.pipeline ? 4u : 0u) +
                                  (drawStreams ? 3u : 0u) + uint32_t(sampleTextures);
    const auto published = primary.offscreen ? count : count-uint32_t(primary.frames.size());
    VkDescriptorPoolSize sizes[] = {{bindings[0].descriptorType, count+published},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, storageCount * count+published},
                                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count},
                                    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                     (1u+(drawStreams ? vk::Device::visibilityImages : vk::Device::deferredImages))*count}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.poolSizeCount = textured ? 4 : 2;
    pool.pPoolSizes = sizes;
    pool.maxSets = published + count * (1 + uint32_t(textured) + uint32_t(culling.pipeline != VK_NULL_HANDLE) +
                                        uint32_t(deferred) + uint32_t(sampleTextures));
    check(vkCreateDescriptorPool(gpu, &pool, nullptr, &descriptors), "Create descriptor pool");

    VkPushConstantRange range{shaderStages, 0, sizeof(ObjectConstants)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    vk::PipelineBatch batch(device);
    VkDescriptorSetLayout sets[4]{};
    if (textured) {
        if (options.clouds && !options.atmosphere)
            throw std::invalid_argument("Clouds require atmospheric lighting");
        {
            trace::Span stage(trace::Kind::RenderStage,0,"materials");
            // Uncharted models can still use ray visibility for primary
            // lights. The field only supplies their indirect response.
            const bool forceVolume = options.gi == GlobalIllumination::Volume;
            const bool volume = !useCache && canVolume && (forceVolume || autoGI);
            // In the built-in visibility Depth view, the resolve and overlays
            // are absent. Visibility, picking and shadow draws can sample
            // images only for cutouts. Keep the validated directory and UV
            // bindings even when the immutable profile rules these out.
            const auto& deferredStages=shaders.deferred;
            const bool directoryOnly = ids && debug==DebugView::Depth && !geometry.alphaTests &&
                !sampleTextures && !trace && !volume && standard::detail::standardShadows(shaders) &&
                !standard::detail::backgroundOrDepth(deferredStages.lighting,deferredStages.resolve,debug,false).empty();
            using NativeUsage=vk::Materials::NativeUsage;
            materials.init(batch,geometry,options.atmosphere,options.clouds,!(trace && shaders.rays.tracedSun),sharedSky,
                           volume ? &voxels : nullptr,options.liveEffects,staging,
                           directoryOnly ? NativeUsage::DirectoryOnly : NativeUsage::Sampled);
            if (forceVolume && !voxels)
                throw std::invalid_argument("Volume GI requires a compatible lit view, shaders and storage buffers");
            if (sharedSky) trace::sample(trace::Kind::ResourceBytes,
                sizeof(uint32_t)*(Environment::brdfWords+(options.atmosphere && !options.liveEffects ? 0 : sharedSky->header.radianceWords())),
                "reusedLighting");
        }
        materialCheck = shaders.validateMaterials;
        supportsPicking = vk::Picking::supported(device.gpu);
        sceneDataLayout = vk::SceneBuffers::createLayout(device);
        sets[0] = materials.layout;
        sets[1] = sceneDataLayout;
        layout.setLayoutCount = 2;
        if (deferred) {
            sets[2] = deferredLayout = vk::createDeferredLayout(device, drawStreams);
            layout.setLayoutCount = 3;
            if (trace) {
                trace::Span stage(trace::Kind::RenderStage,0,"rayScene");
                tracing.init(device, vertices.handle, indices.handle, geometry, count, useCache,
                             filterLight ? vk::LightingFilter::bindingCount : 0, software, grouped,
                             materials.lighting->distribution,shaders.rays.partitionedTriangles,staging);
                sets[3] = tracing.layout;
                layout.setLayoutCount = 4;
            }
        }
        layout.pSetLayouts = sets;
    }
    check(vkCreatePipelineLayout(gpu, &layout, nullptr, &sceneLayout), "Create scene pipeline layout");
    effects.init(device,batch,options,textured,count);
    if (voxels) {
        voxels.init(batch,shaders.voxels,materials.layout,sceneDataLayout,geometry,vertices.handle,indices.handle);
        if (trace) {
            shaders.rays.lighting = shaders.rays.voxelLighting;
            shaders.rays.overlay = shaders.rays.voxelOverlay;
        } else {
            shaders.fragment = shaders.voxels.forward;
            shaders.deferred.lighting = shaders.voxels.lighting;
        }
        std::cout << "Indirect: voxel sky visibility and solar bounce\n";
    }
    if (sampleTextures) feedback.init(device,batch,sceneDataLayout,deferredLayout,geometry);
    poses.initSkin(device,batch,count,geometry,materials,staging);
    effects.initFog(device,batch,options,count,{sets,layout.setLayoutCount},useCache,software && trace,bool(voxels));
    if (useCache) {
        trace::Span stage(trace::Kind::RenderStage,0,"surfaceCache");
        cache.init(device,batch,sets,geometry,shaders.rays,effects.fog.tile,options,
                   surfacePreparation,software,staging);
    }
    if (filterLight) {
        const auto gatherProfile=cache.gatherProfile(shaders.rays);
        if (grouped) filter.queue.init(device,batch,sets,shaders.rays,gatherProfile);
        filter.init(device,batch,sceneLayout,shaders.rays,gatherProfile,options.diagnostics);
        std::cout << "Indirect gather: " << (grouped ? "grouped compute" : "fragment") << '\n';
        adaptiveSampling = quality != RayQuality::Ultra && options.adaptiveSampling;
        adaptiveCuts = quality != RayQuality::Ultra && options.adaptiveCuts;
        std::cout << "Indirect sampling: " << (adaptiveSampling ? "adaptive" : "fixed")
                  << ", cuts " << (adaptiveCuts ? "adaptive" : "uniform") << '\n';
    }
    if (options.antialiasing == AntiAliasing::Temporal && !deferred)
        throw std::invalid_argument("Temporal AA requires a deferred renderer");
    if (deferred && debug == DebugView::Lit && options.antialiasing != AntiAliasing::Off &&
        (formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        temporal.init(device,count);
    else if (options.antialiasing == AntiAliasing::Temporal)
        throw std::invalid_argument("Temporal AA requires a lit view with filterable HDR color");
    motionVectors = temporal && shaders.motionVectors;
    if (temporal && materials.stream && shaders.decalHistory)
        decalHistory.init(device,batch,sceneLayout);
    primary.requestScale(options.renderScale,bool(temporal),options.antialiasing);
    if (primary.renderScale != options.renderScale)
        std::cout << "Temporal upscaling unavailable. Rendering at native resolution.\n";
    using vk::Raster;
    if (trace && !shaders.rays.reference.empty() && debug == DebugView::Lit) {
        VkFormatProperties capabilities{};
        vkGetPhysicalDeviceFormatProperties(device.gpu, vk::referenceFormat, &capabilities);
        const VkFormatFeatureFlags required = (software ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) |
                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((capabilities.optimalTilingFeatures & required) == required)
            pathTracer.init(device, batch, sceneLayout, shaders.rays.reference, options.reference, options.pathTrace,
                            {sets, software ? layout.setLayoutCount : 0u});
    }
    primary.reference = options.pathTrace;
    if (pathTracer.available()) cameraPrimitives.init(geometry);
    // An empty binding has no legal draw ranges. Keep its clears and
    // fullscreen passes, without compiling unreachable mesh programs.
    std::array<bool,3> widths{false,false,!geometry.backgroundOnly};
    for (const auto& primitive:geometry.rayPrimitives) {
        const auto width=elementWidth(primitive.topology);
        if (!width) throw std::invalid_argument("Invalid primitive topology");
        widths[width-1]=true;
    }
    const auto drawPrograms=[&](DrawPrograms& programs,VkFormat format,ShaderPair pair,Raster pass,
                                std::string_view label={}) {
        for (uint32_t slot=0;slot<widths.size();++slot)
            if (widths[slot])
                batch.graphics(programs[slot],sceneLayout,format,pair,pass,{},label,vk::listTopology(slot+1));
    };
    if (deferred) {
        ao.init(device, sceneLayout, options.ambient, options.ambientRadius);
        std::cout << "GTAO: " << (ao.temporal ? "temporal" : ao.filter ? "spatial" : "off")
                  << " | radius " << ao.radius << " m\n";
        const auto& d = shaders.deferred;
        const auto shade = inspectCache && !shaders.rays.cacheInspector.empty() ? shaders.rays.cacheInspector :
                           filterLight ? shaders.rays.filteredLighting : useCache ? shaders.rays.cacheLighting :
                           trace ? shaders.rays.lighting : d.lighting;
        const auto compact = standard::detail::backgroundOrDepth(shade,ids ? d.resolve : std::span<const uint32_t>{},
                                                                  debug,geometry.backgroundOnly);
        if (ids) {
            using Shader=std::span<const uint32_t>;
            const auto opaque=device.pullRasterUVs ? Shader(pulledVisibilityVS) : Shader(visibilityVS);
            const auto cutout=device.pullRasterUVs ? Shader(pulledCutoutVisibilityVS) : Shader(cutoutVisibilityVS);
            drawPrograms(scene,vk::visibilityFormat,{opaque,visibilityPS},Raster::Visibility);
            drawPrograms(cutoutVisibility,vk::visibilityFormat,{cutout,cutoutVisibilityPS},Raster::CutoutVisibility);
            if (compact.empty())
                batch.graphics(resolve, sceneLayout, vk::gbufferFormats[0], {fullscreenVS, d.resolve}, Raster::Resolve);
        } else {
            drawPrograms(scene, vk::gbufferFormats[0], {d.gbufferVertex, d.gbufferFragment}, Raster::GBuffer);
        }
        const auto label = compact.empty() ? "lighting" : debug==DebugView::Depth ? "depth" : "background";
        batch.graphics(lighting, sceneLayout, device.cameraFormat, {fullscreenVS, compact.empty() ? shade : compact},
                       Raster::Lighting, {}, label);
    } else {
        drawPrograms(scene, device.cameraFormat, shaders, Raster::Forward);
        if (textured && !shaders.skyFragment.empty())
            batch.graphics(lighting, sceneLayout, device.cameraFormat, {fullscreenVS, shaders.skyFragment}, Raster::Lighting);
    }
    if (materials.set) {
        // Deferred inspection returns after the fullscreen draw.
        if (!deferred || debug == DebugView::Lit) {
            ShaderPair overlay = shaders;
            const bool rawCache = useCache && !filterLight && !shaders.rays.rawCacheOverlay.empty();
            if (trace && (filterLight || rawCache) && !shaders.cacheOverlayVertex.empty())
                overlay.vertex = shaders.cacheOverlayVertex;
            if (trace) overlay.fragment = filterLight ? shaders.rays.cacheOverlay :
                                          rawCache ? shaders.rays.rawCacheOverlay : shaders.rays.overlay;
            if (geometry.prewarmOverlays && !geometry.backgroundOnly) {
                drawPrograms(blended,device.cameraFormat,overlay,deferred ? Raster::Overlay : Raster::Blended);
            } else if (!geometry.backgroundOnly) {
                // Material tables can change while a geometry binding
                // survives. Retain the two borrowed stages, but avoid the
                // driver's overlay compiler until a table can use it.
                auto& program=pendingOverlay.emplace();
                program.vertex.assign(overlay.vertex.begin(),overlay.vertex.end());
                program.fragment.assign(overlay.fragment.begin(),overlay.fragment.end());
            }
            if (geometry.transmissiveMaterials) {
                const auto dual=standard::detail::dualTransmissionShader(overlay);
                dualTransmission=device.dualSourceBlend && !dual.empty();
                combineTransmission=dualTransmission || (device.setColorWriteMask && !device.vertexTints && !dual.empty());
                if (dualTransmission) {
                    overlay.fragment=dual;
                    drawPrograms(transmission[0],device.cameraFormat,overlay,
                                 deferred ? Raster::OverlayTransmissionDual : Raster::TransmissionDual,"transmissionDual");
                } else {
                    const Raster first=deferred ? Raster::OverlayTransmissionR : Raster::TransmissionR;
                    constexpr std::array labels{"transmissionRed","transmissionGreen","transmissionBlue"};
                    const uint32_t countRGB=device.setColorWriteMask ? 1u : uint32_t(transmission.size());
                    for (uint32_t i=0;i<countRGB;++i)
                        drawPrograms(transmission[i],device.cameraFormat,overlay,Raster(uint32_t(first)+i),
                                       device.setColorWriteMask ? "transmissionRGB" : labels[i]);
                }
            }
        }
    }
    if (materials.shadowImage()) {
        batch.graphics(materials.shadowPipeline, sceneLayout, VK_FORMAT_UNDEFINED, shaders, Raster::Shadow);
        if (!shaders.cutoutShadowVertex.empty() && !shaders.cutoutShadowFragment.empty())
            batch.graphics(materials.cutoutShadow, sceneLayout, VK_FORMAT_UNDEFINED,
                {shaders.cutoutShadowVertex,shaders.cutoutShadowFragment}, Raster::CutoutShadow);
    }
    if (graphics.program) {
        effect=std::make_unique<vk::FrameEffect>(device);
        effect->init(batch,*graphics.program,count);
    }
    // No command recording or accessor may observe a partially filled
    // batch. Owners already hold all layouts and survive every worker.
    // Measure the driver component independently of frame allocations.
    // A trace can distinguish compilation from first submission without
    // enabling executable statistics or changing pipeline creation flags.
    const auto pipelineMemory=[&](std::string_view stage) {
        if (!device.reportsBudget() || !trace::ticket()) return;
        uint64_t local{},budget{};
        vk::visitHeapStats(device,[&](const HeapMemory& heap) {
            if (heap.deviceLocal) { local+=heap.usage; budget+=heap.budget; }
        });
        trace::sample(trace::Kind::DriverLocal,local,stage);
        trace::sample(trace::Kind::DriverBudget,budget,stage);
    };
    pipelineMemory("beforePipelines");
    {
        trace::Span pipelines(trace::Kind::Pipeline,options.pipelineWorkers);
        batch.finish(options.pipelineWorkers,profile || bool(onTimings),options.pipelineStatistics);
    }
    pipelineMemory("afterPipelines");
    captureLens = options.captureLens;
    if (captureLens && !effects.optics) throw std::invalid_argument("Lens capture requires a lit view with optics");
    if (primary.reference && !pathTracer.pipeline)
        throw std::invalid_argument("Path tracing requires lit mode and 32-bit floating-point targets");
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &sampledLayoutHandle;
    range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DisplayConstants)};
    check(vkCreatePipelineLayout(gpu, &layout, nullptr, &postLayout), "Create post pipeline layout");
    // A replacement library can be staged while the window is minimized
    // or its presentation surface is lost. Defer native queries in that case.
    resetDisplayPass(inheritedFormat != VK_FORMAT_UNDEFINED ? inheritedFormat :
                     window ? chooseFormat(device.gpu,device.surface).format : offscreenFormat(device.gpu));
    for (auto& frame : primary.frames)
        initFrame(frame,primary.offscreen);
    if (!options.lazyViewports)
        for (unsigned i = 0; i < options.viewportCapacity; ++i) reserveViewport();
    if (uniform && !graphics.panorama) graphics.uniform=materials.lighting;
    return true;
}

ViewportState& Renderer::Impl::reserveViewport() {
    if (reservedSlots >= graphics.requested.viewportCapacity)
        throw std::length_error("No free viewport slots. Set RendererOptions::viewportCapacity during creation.");
    auto slot = std::make_unique<ViewportState>();
    auto& vp = *slot;
    vp.offscreen = true;
    if (graphics.requested.onViewportTimings) {
        vp.timings = [this,&vp](std::span<const PassTiming> passes) {
            graphics.requested.onViewportTimings(vp.handle,passes);
        };
    }
    // Descriptor pools retain sets until this geometry binding retires.
    // A partially allocated slot must not be handed to the next caller.
    ++reservedSlots;
    try {
        for (auto& frame : vp.frames) initFrame(frame,true);
        viewports.push_back(std::move(slot));
    } catch (...) {
        destroyView(vp);
        throw;
    }
    return vp;
}

void Renderer::Impl::initFrame(Frame& frame, bool offscreen) {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = device.family;
    check(vkCreateCommandPool(gpu, &pool, nullptr, &frame.pool), "Create command pool");
    VkCommandBufferAllocateInfo cmd{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cmd.commandPool = frame.pool;
    cmd.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(gpu, &cmd, &frame.cmd), "Allocate command buffer");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateFence(gpu, &fence, nullptr, &frame.completed), "Create frame fence");
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (!offscreen) check(vkCreateSemaphore(gpu, &semaphore, nullptr, &frame.acquired), "Create acquire semaphore");
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = descriptors;
    set.descriptorSetCount = 1;
    set.pSetLayouts = &sampledLayoutHandle;
    check(vkAllocateDescriptorSets(gpu, &set, &frame.sampledColor), "Allocate texture descriptor");
    if (offscreen)
        check(vkAllocateDescriptorSets(gpu,&set,&frame.published),"Allocate camera output descriptor");
    if (sceneDataLayout) {
        set.pSetLayouts = &sceneDataLayout;
        check(vkAllocateDescriptorSets(gpu, &set, &frame.sceneData.set), "Allocate GPU scene descriptor");
        if (device.pullRasterUVs) {
            // Alias the live geometry. This includes skinned positions
            // and deformed UVs, without exposing the pose history tail.
            const VkDescriptorBufferInfo streams[]{
                {vertices.handle,0,rasterVertexBytes},{indices.handle,0,VkDeviceSize(indexCount)*sizeof(uint32_t)}
            };
            VkWriteDescriptorSet writes[2]{};
            for (uint32_t i=0;i<2;++i) {
                auto& w=writes[i];
                w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet=frame.sceneData.set;
                w.dstBinding=5+i;
                w.descriptorCount=1;
                w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                w.pBufferInfo=&streams[i];
            }
            vkUpdateDescriptorSets(gpu,2,writes,0,nullptr);
        }
    }
    if (deferredLayout)
        frame.deferred.init(device, descriptors, deferredLayout, vertices.handle, indices.handle, drawStreams);
    if (feedback) feedback.allocate(device,descriptors,frame.feedback);
    poses.initFrame(device,frame.pose,vertices.handle);
    if (trace) tracing.initFrame(device, frame.rays);
    if (temporal) frame.resolveColor = temporal.allocate(device);
    effects.allocate(device,frame.cameraPasses);
    if (culling.pipeline) {
        set.pSetLayouts = &culling.bindings;
        check(vkAllocateDescriptorSets(gpu, &set, &frame.indirect.set), "Allocate GPU culling descriptor");
    }
    frame.effectIndex=frameCount++;
}

void Renderer::Impl::releaseTargets(ViewportState& vp) {
    vp.setTargetPlan(nullptr);
    device.destroy(vp.gatherWork);
    vp.demand.scene = 0;
    for (auto& frame : vp.frames) {
        frame.feedback.scene = 0;
        frame.particles.destroy(device);
        frame.targets.ao.destroy(device);
        frame.targets.light.destroy(device);
        frame.targets.volume.destroy(device);
        frame.targets.motion.destroy(device);
        frame.targets.defocus.destroy(device);
        frame.targets.optics.destroy(device);
        for (auto& target : frame.targets.gbuffer) device.destroy(target);
        device.destroy(frame.targets.ids);
        device.destroy(frame.targets.msaa);
        device.destroy(frame.targets.depth);
        device.destroy(frame.targets.hdr);
        device.destroy(frame.targets.backdrop);
        device.destroy(frame.targets.resolved);
        device.destroy(frame.targets.particleLayer);
        device.destroy(frame.targets.particleScene);
        device.destroy(frame.targets.effect);
        device.destroy(frame.targets.scaleState);
        device.destroy(frame.targets.decalAge);
        device.destroy(frame.targets.texture);
        frame.outputReady = false;
        frame.targets.paired = false;
        frame.targets.priorStages.clear();
        frame.display.reset();
    }
    // This also covers a failure partway through binding the second slot.
    for (auto block : vp.transientBlocks) vmaFreeMemory(device.allocator, block);
    vp.transientBlocks.clear();
}

void Renderer::Impl::releaseSurface() {
    for (auto& output : outputs) {
        vkDestroySemaphore(gpu, output.rendered, nullptr);
        vkDestroyImageView(gpu, output.view, nullptr);
    }
    outputs.clear();
    if (swapchain) vkDestroySwapchainKHR(gpu, swapchain, nullptr);
    swapchain = {};
    presentClock = {};
    device.destroy(pixels);
    device.destroy(sparePixels);
    pixelCapacity = spareCapacity = 0;
    canRetain = false;
}

// Called after the last submission drains, both for a closed tab and
// for full teardown. Keep the command pools, fixed bindings and descriptor
// sets from initFrame so re-opening a slot never consumes a second set.
void Renderer::Impl::releaseView(ViewportState& vp) {
    releaseTargets(vp);
    vp.demand = {};
    vp.textureHistory = {};
    for (auto& frame : vp.frames) {
        frame.profiler.releaseGather();
        device.destroy(frame.surfaces.mapping);
        frame.surfaces = {};
        frame.rays.destroy(device);
        frame.rays = {.set = frame.rays.set};
        frame.deferred.releasePackets(device);
        device.destroy(frame.pose.upload);
        device.destroy(frame.pose.tasks);
        frame.pose.taskBinding = VK_NULL_HANDLE;
        const auto indirect = frame.indirect.set;
        frame.indirect.destroy(device);
        frame.indirect = {};
        frame.indirect.set = indirect;
        frame.pick.destroy(device);
        frame.pick = {};
        frame.sceneData.destroy(device);
        frame.sceneData = {.set = frame.sceneData.set};
        frame.canvas.destroy(device);
        device.destroy(frame.textureUpload);
        device.destroy(frame.feedback.readback);
        frame.feedback.capacity = 0;
    }
}

void Renderer::Impl::destroyView(ViewportState& vp) {
    releaseView(vp);
    for (auto& frame : vp.frames) {
        frame.cameraPasses.destroy(device);
        frame.deferred.destroy(device);
        device.destroy(frame.pose.joints);
        vkDestroyFence(gpu, frame.completed, nullptr);
        vkDestroySemaphore(gpu, frame.acquired, nullptr);
        vkDestroyCommandPool(gpu, frame.pool, nullptr);
    }
}

void Renderer::Impl::finishUploads() {
    materials.finishLayers();
    if (libraryUpload) libraryUpload->drain();
    libraryUpload.reset();
}

Renderer::Impl::~Impl() {
    if (!gpu)
        return;
    // An unpublished binding has only submitted private uploads. Its
    // destinations must outlive those copies, but cancelling it must not
    // drain the old world's later frames. Fall back on any wait failure.
    bool drain = !retired;
    if (speculative && !device.faults.lost()) {
        try {
            finishUploads();
            drain = false;
        } catch (const std::exception& e) {
            std::cerr << "Could not finish level uploads: " << e.what() << '\n';
        }
    }
    const auto completion = drain ? vkDeviceWaitIdle(gpu) : VK_SUCCESS;
    if (!device.faults.lost() && completion == VK_ERROR_DEVICE_LOST) {
        try {
            device.faults.observe(completion,"Drain device during teardown");
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
        }
    }
    if (drain && !speculative && completion == VK_SUCCESS && !device.faults.lost()) {
        try {
            resolveResults();
        } catch (const std::exception& error) {
            ++vk::errors;
            std::cerr << "GPU result check failed: " << error.what() << '\n';
        }
    }
    vkDestroyFence(gpu,retirement,nullptr);
    destroyView(primary);
    for (auto& vp : viewports) destroyView(*vp);
    releaseSurface();
    post.reset();
    vkDestroyPipeline(gpu,layerPipeline,nullptr);
    canvas.destroy(device);
    particles.reset();
    temporal.destroy(device);
    effects.destroy(device);
    filter.destroy(device);
    cache.destroy(device);
    picking.destroy(device);
    feedback.destroy(device);
    pathTracer.destroy(device);
    ao.destroy(device);
    vkDestroyPipeline(gpu, lighting, nullptr);
    vkDestroyPipeline(gpu, resolve, nullptr);
    auto release=[&](const DrawPrograms& list) {
        for (auto handle:list) vkDestroyPipeline(gpu,handle,nullptr);
    };
    release(scene);
    release(cutoutVisibility);
    release(blended);
    for (const auto& channel:transmission) release(channel);
    vkDestroyPipeline(gpu, decalHistory.pipeline, nullptr);
    vkDestroyPipelineLayout(gpu, sceneLayout, nullptr);
    vkDestroyPipelineLayout(gpu, postLayout, nullptr);
    vkDestroyDescriptorPool(gpu, descriptors, nullptr);
    culling.destroy(device);
    poses.destroy(device);
    vkDestroyDescriptorSetLayout(gpu, sampledLayoutHandle, nullptr);
    vkDestroyDescriptorSetLayout(gpu, sceneDataLayout, nullptr);
    vkDestroyDescriptorSetLayout(gpu, deferredLayout, nullptr);
    vkDestroySampler(gpu, sampler, nullptr);
    tracing.destroy(device);
    device.destroy(indices);
    device.destroy(vertices);
}

uint64_t Renderer::Impl::frameLeases() const noexcept {
    uint64_t count=retiring ? retiring->frameLeases() : 0;
    auto visit=[&](const ViewportState& vp) {
        for (const auto& frame : vp.frames) count+=bool(frame.display);
    };
    visit(primary);
    for (const auto& vp : viewports) visit(*vp);
    return count;
}

bool Renderer::Impl::markRetirement() {
    if (retiring || materials.stream || !viewports.empty()) return false;
    if (device.allocationLimit) {
        uint64_t used{};
        vk::visitHeapStats(device,[&](const HeapMemory& heap) { used+=heap.allocated; });
        if (used>device.allocationLimit/2) return false;
    }
    // This marker is ordered after all previous graphics work. The
    // swapchain, present semaphores and their views move to the new owner.
    VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence marker{};
    const auto created=vkCreateFence(gpu,&info,nullptr,&marker);
    if (created==VK_ERROR_OUT_OF_HOST_MEMORY || created==VK_ERROR_OUT_OF_DEVICE_MEMORY) return false;
    device.faults.check(created,"Create level retirement fence");
    const VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    const auto result=vkQueueSubmit2(device.queue,1,&submit,marker);
    if (result!=VK_SUCCESS) {
        vkDestroyFence(gpu,marker,nullptr);
        device.faults.check(result,"Fence previous level");
    }
    retirement=marker;
    return true;
}

void Renderer::Impl::collectRetirement() {
    if (!retiring) return;
    trace::Span release(trace::Kind::RenderStage,retiring->frameLeases(),"retireBinding");
    device.faults.check(vkWaitForFences(gpu,1,&retiring->retirement,VK_TRUE,UINT64_MAX),
                        "Finish previous level");
    auto old=std::move(retiring);
    old->retired=true;
    old->resolveResults(&onTimings);
}

void Renderer::Impl::resolveResults(const TimingCallback* inherited) {
    collectRetirement();
    cache.completeThrough(serial);
    materials.collectPatch();
    auto collect = [&](ViewportState& vp) {
        for (size_t i = 0; i < vp.frames.size(); ++i) {
            auto& frame = vp.frames[(vp.nextFrame + i) % vp.frames.size()];
            // All callers have drained this queue or waited on its last
            // submission. Release leases even for cameras that stop drawing.
            frame.display.reset();
            frame.profiler.resolve(device,profile,inherited && &vp==&primary ? *inherited : timings(vp));
            frame.indirect.resolve(device,culling);
            frame.pick.resolve(device);
        }
    };
    collect(primary);
    for (auto& vp : viewports) collect(*vp);
}

vk::FrameGraph& Renderer::Impl::graph(const ViewportState& vp, Capture capture, vk::FrameGraph::Sun sun, vk::FrameGraph::Visibility visibility,
                                      bool pick, bool shared, bool sprites) {
    const size_t flags = 16 * size_t(sprites) + 8 * size_t(vp.upscale()) + 4 * size_t(shared) + 2 * size_t(vp.offscreen) + size_t(pick);
    auto& cached = graphs[((flags * 3 + size_t(visibility)) * sunModes + size_t(sun)) * 3 + size_t(capture)];
    if (!cached) {
        // Sun::Absent is reserved for the reference path on a textured renderer.
        const vk::FrameFeatures features{
            .rays = trace, .pathTrace = vp.reference, .cache = !vp.reference && bool(cache),
            .filterLighting = !vp.reference && bool(filter), .splitLighting = !vp.reference && filter.split(),
            .temporalAA = !vp.reference && bool(temporal), .upscale = vp.upscale(),
            .volumeTile = vp.reference ? 0u : effects.fog.tile, .optics = bool(effects.optics), .captureLens = captureLens,
            .meter = bool(effects.metering), .software = trace && software, .atmosphere = bool(materials.sky()),
            .defocus = !vp.reference && bool(effects.defocus), .motion = !vp.reference && bool(effects.motion), .quality = quality,
            .deformation = bool(poses), .grouped = !vp.reference && bool(filter.queue),
            .localExposure = bool(effects.exposureGrid), .picking = pick, .offscreen = vp.offscreen, .sharedTransport = shared,
            .textureFeedback = !vp.reference && bool(feedback), .textureStreaming = bool(materials.stream),
            .decalHistory = !vp.reference && bool(decalHistory), .voxelLighting = !vp.reference && bool(voxels),
            .frameEffect = bool(effect), .particles = sprites, .clearcoat=device.clearcoatMaterials,.opticalLayers=device.opticalLayers,
            .surfaceLookup = !vp.reference && cache.hasLookup()};
        cached = std::make_unique<vk::FrameGraph>(sun, device.samples != VK_SAMPLE_COUNT_1_BIT, capture, visibility, path,
                       vp.reference ? AmbientMode::Off : ao.mode, features);
        if (profile) {
            std::cout << "Compiled graph";
            for (const auto& step : cached->plan().steps)
                std::cout << "  " << step.name << " [" << step.barriers.size() << " barriers]";
            std::cout << '\n';
            for (const auto& resource : cached->plan().resources)
                if (resource.first != rg::unused)
                    std::cout << "  " << resource.name << (resource.imported ? " imported" : " transient")
                              << "  steps " << resource.first << ".." << resource.last << '\n';
        }
    }
    return *cached;
}

void Renderer::Impl::resetDisplayPass(VkFormat target) {
    if (debug != DebugView::Lit) setDisplayPass({"cosmic.inspect", inspectPS}, target);
    else if (!forwardOcclusion) setDisplayPass({"cosmic.composite", deferredCompositePS}, target);
    else setDisplayPass({"cosmic.composite", compositePS}, target);
}

void Renderer::Impl::setDisplayPass(DisplayPass pass, VkFormat target) {
    if (pass.name.empty() || pass.version != 1)
        throw std::invalid_argument("cosmic.display requires a named version 1 display pass");
    auto candidate = std::make_shared<DisplayPipeline>();
    candidate->gpu = gpu;
    candidate->name = pass.name;
    candidate->shader.assign(pass.fragment.begin(), pass.fragment.end());
    candidate->handle = device.pipeline(postLayout, target, {fullscreenVS, candidate->shader}, vk::Raster::Display);
    if (graphics.requested.viewportCapacity && format != target) {
        const auto pipeline = device.pipeline(postLayout,target,{fullscreenVS,viewportPS},vk::Raster::Display);
        // Initial creation or a format change after all frame fences.
        vkDestroyPipeline(gpu,layerPipeline,nullptr);
        layerPipeline = pipeline;
    }
    post = std::move(candidate);
    format = target;
    if (profile) std::cout << "cosmic.display uses " << post->name << '\n';
}

void Renderer::Impl::bindTargets(ViewportState& vp, Frame& frame) {
    // The ordered overlay pass samples a private copy between rough
    // surfaces. It cannot alias any of the current render attachments.
    if (!vp.reference && std::ranges::contains(transmissionLayers,TransmissionLayer::Rough))
        device.image(frame.targets.backdrop,vp.rasterSize,device.cameraFormat,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_SAMPLE_COUNT_1_BIT);
    // The shared shader also runs for opaque surfaces. Bind an immutable
    // sampled view when the scene has no transmissive materials.
    if (frame.sceneData.set) frame.sceneData.bindBackdrop(device,
        frame.targets.backdrop.view ? frame.targets.backdrop.view : materials.lighting->brdf.view);
    if (vp.offscreen)
        device.image(frame.targets.texture,vp.extent,format,VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT);
    if (!vp.reference && ao.reduce) frame.targets.ao.bindPyramid(device, ao.inputLayout, frame.targets.depth.view);
    if (!vp.reference && effects.motion)
        effects.motion.bind(device,frame.cameraPasses.shutterSet,sampler,frame.targets.motion,frame.targets.focusSource(),frame.targets.gbuffer[3]);
    if (!vp.reference && effects.defocus)
        effects.defocus.bind(device,frame.cameraPasses.pupilSet,sampler,frame.targets.defocus,frame.targets.pinholeSource());
    if (effects.exposureGrid)
        effects.exposureGrid.bind(device,frame.cameraPasses.gridSets,sampler,frame.targets.optics.grid,frame.targets.linearSource());
    if (effects.optics)
        effects.optics.bind(device, frame.cameraPasses.optical, sampler, frame.targets.optics, frame.targets.linearSource(), frame.cameraPasses.meter.result.handle);
    const auto& output=effect ? frame.targets.effect : frame.targets.displaySource();
    VkDescriptorImageInfo texture{sampler, output.view, sampledLayout};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = frame.sampledColor;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &texture;
    VkDescriptorBufferInfo lut{graphics.tables.handle, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet storage{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    storage.dstSet = frame.sampledColor;
    storage.dstBinding = 1;
    storage.descriptorCount = 1;
    storage.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    storage.pBufferInfo = &lut;
    const VkWriteDescriptorSet writes[] = {write, storage};
    vkUpdateDescriptorSets(gpu, 2, writes, 0, nullptr);
    if (vp.offscreen) {
        texture.imageView = frame.targets.texture.view;
        write.dstSet = storage.dstSet = frame.published;
        const VkWriteDescriptorSet publication[] = {write,storage};
        vkUpdateDescriptorSets(gpu,2,publication,0,nullptr);
    }
}

bool Renderer::Impl::refreshSurface() try {
    int w{}, h{};
    if (!SDL_GetWindowSizeInPixels(window, &w, &h))
        throw std::runtime_error(SDL_GetError());
    if (w <= 0 || h <= 0 || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED))
        return false;
    const bool reconnect = presentation.reconnect;
    if (reconnect) {
        device.faults.check(vkDeviceWaitIdle(gpu),"Wait for lost window surface");
        resolveResults();
        releaseSurface();
        device.reconnect(*window);
        presentation.reconnect = false;
        ++surfaceReconnects;
    }
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.gpu, device.surface, &caps), "Query surface capabilities");
    auto next = caps.currentExtent;
    if (next.width == UINT32_MAX) {
        next.width = std::clamp(uint32_t(w), caps.minImageExtent.width, caps.maxImageExtent.width);
        next.height = std::clamp(uint32_t(h), caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!next.width || !next.height) return false;
    presentation.resizePending = false;
    const bool sizeChanged = next.width != primary.extent.width || next.height != primary.extent.height;
    if (!presentation.invalid && !sizeChanged) return true;
    presentation.invalid = true;
    if (!reconnect) {
        device.faults.check(vkDeviceWaitIdle(gpu),"Wait for old swapchain");
        resolveResults();
        releaseSurface();
    }
    const auto chosen = chooseFormat(device.gpu,device.surface);
    // Keep camera histories and render targets when a new swapchain has
    // the same layout. None of the working images are swapchain images.
    if (sizeChanged || format != chosen.format) {
        releaseTargets(primary);
        invalidatePreparedTargets();
    }
    primary.extent = next;
    if (format != chosen.format) {
        setDisplayPass({post->name, post->shader}, chosen.format);
        for (auto& vp : viewports) releaseTargets(*vp);
    }
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = device.surface;
    info.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount)
        info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageFormat = format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = primary.extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    canCapture = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (canCapture)
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = vk::Presentation::compositeAlpha(caps.supportedCompositeAlpha);
    activeMode = PresentMode::Fifo;
    if (requestedMode != PresentMode::Fifo) {
        const auto modes = vk::enumerate<VkPresentModeKHR>([&](uint32_t* n, VkPresentModeKHR* out) {
            return vkGetPhysicalDeviceSurfacePresentModesKHR(device.gpu, device.surface, n, out);
        });
        if (std::ranges::contains(modes, vulkanMode(requestedMode))) activeMode = requestedMode;
    }
    info.presentMode = vulkanMode(activeMode);
    info.clipped = VK_TRUE;
    presentClock.configure(device,info);
    VkSwapchainKHR created{};
    check(vkCreateSwapchainKHR(gpu, &info, nullptr, &created), "Create swapchain");
    swapchain = created;
    presentClock.begin(device,swapchain);
    const auto images = vk::enumerate<VkImage>([&](uint32_t* n, VkImage* out) {
        return vkGetSwapchainImagesKHR(gpu, swapchain, n, out);
    });
    std::cout << "Presentation: " << modeName(activeMode) << " | " << images.size() << " images";
    if (requestedMode != activeMode) std::cout << " | " << modeName(requestedMode) << " unavailable";
    std::cout << '\n';
    for (auto image : images) {
        auto& output = outputs.emplace_back();
        output.image = image;
        output.view = device.imageView(image, format, VK_IMAGE_ASPECT_COLOR_BIT);
        // Presentation can outlive a frame fence. Reuse this semaphore only upon reacquiring its image.
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(gpu, &semaphore, nullptr, &output.rendered), "Create present semaphore");
    }
    ++surfaceRevision;
    presentation.invalid = false;
    return true;
} catch (const vk::SurfaceChange& change) {
    // Includes loss between a valid capability query and swapchain creation.
    return presentation.accept(change.result,"Refresh window surface");
}

void Renderer::Impl::allocateTargets(ViewportState& vp, const vk::FrameGraph& compiled) {
    if (!vp.reference && filter.queue)
        device.localBuffer(vp.gatherWork,vk::RayQueue::bytes(vp.rasterSize),
                           vk::RayQueue::usage(graphics.requested.pipelineStatistics,device.timestampBits));
    const bool share = vp.offscreen && &vp == &primary && graphics.requested.shareFrameScratch;
    compiled.allocate(device,vp.rasterSize,vp.extent,{&vp.frames[0].targets,&vp.frames[1].targets},
                      vp.transientBlocks,reuseTargets,share);
    for (auto& frame : vp.frames) bindTargets(vp,frame);
    if (effect) {
        for (size_t i=0;i<vp.frames.size();++i) {
            const auto& frame=vp.frames[i];
            effect->bind(frame.effectIndex,sampler,frame.targets.displaySource().view,vp.frames[1-i].targets.effect.view);
        }
    }
    if (effects.metering) {
        for (size_t i = 0; i < vp.frames.size(); ++i)
            effects.metering.bind(device, vp.frames[i].cameraPasses.meter, vp.frames[i].targets.linearSource(), vp.frames[1-i].cameraPasses.meter);
    }
    // Both history images must exist before either slot binds its predecessor.
    if (deferredLayout) {
        for (size_t i = 0; i < vp.frames.size(); ++i) {
            const auto& prior = vp.frames[(i + vp.frames.size() - 1) % vp.frames.size()].targets;
            if (vp.reference)
                tracing.bindPrevious(device, vp.frames[i].rays, prior.hdr.view, vp.frames[i].targets.hdr.view);
            else
                vp.frames[i].deferred.bindTargets(device, vp.frames[i].targets, prior.ao.history);
            if (!vp.reference && filter)
                vp.frames[i].targets.light.bind(device, vp.frames[i].rays.set, prior.light, vp.gatherWork.handle);
            if (!vp.reference && temporal)
                temporal.bind(device, vp.frames[i].resolveColor, sampler, vp.frames[i].targets, prior);
        }
    }
    vp.setTargetPlan(&compiled);
    vp.targetReference = vp.reference;
    vp.targetUpscale = vp.upscale();
    vp.historyReady = false;
    vp.previousScene = 0;
    ++vp.targetRevision;
    if (vp.upscale())
        std::cout << "Temporal input: " << vp.rasterSize.width << " x " << vp.rasterSize.height << '\n';
    std::cout << "Viewport: " << vp.extent.width << " x " << vp.extent.height << '\n';
}

void Renderer::Impl::drawScene(const ViewportState& vp, Frame& frame, const View& view, std::span<const Draw> draws,
                               const RenderScene* world, bool indirect, vk::FrameGraph::Command pass, vk::PassProfiler* detail) {
    using Command = vk::FrameGraph::Command;
    using Part = vk::LightingMarkers::Part;
    const bool ids = pass == Command::Visibility;
    const bool material = pass == Command::Resolve || pass == Command::GBuffer;
    const bool light = pass == Command::Lighting;
    const bool forward = pass == Command::Scene;
    auto cmd = frame.cmd;
    const auto& targets = frame.targets;
    std::array<VkRenderingAttachmentInfo, vk::gbufferFormats.size()> colors{};
    const uint32_t count = material ? uint32_t(vk::materialFormats(device.clearcoatMaterials,device.opticalLayers).size()) : 1;
    for (uint32_t i = 0; i < count; ++i) {
        auto& attachment = colors[i];
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        attachment.imageView = material ? targets.gbuffer[i].view : ids ? targets.ids.view : targets.hdr.view;
        attachment.imageLayout = colorLayout;
        attachment.loadOp = light || (pass == Command::Resolve && resolve) ?
                            VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    auto& color = colors.front();
    if (ids) {
        color.clearValue.color.uint32[0] = color.clearValue.color.uint32[1] = UINT32_MAX;
    } else if (forward && lighting) {
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    if (targets.msaa.handle) {
        color.imageView = targets.msaa.view;
        color.resolveImageView = targets.hdr.view;
        color.resolveImageLayout = colorLayout;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = targets.depth.view;
    depth.imageLayout = light ? vk::readOnlyDepth : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = light ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = light ? VK_ATTACHMENT_STORE_OP_NONE : forward ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil.depth = forward ? 1.f : 0.f;
    const auto rough=[&](auto i) {
        const auto& draw=draws[i];
        return draw.transmission && transmissionLayers[uint32_t(draw.material.x)]==TransmissionLayer::Rough;
    };
    const bool backdrop = (forward || light) && targets.backdrop.handle && std::ranges::any_of(frame.panes,rough);
    if (backdrop) {
        // A transmission sample needs both the resolved scene and the
        // original depth and MSAA values when the render pass resumes.
        if (forward) depth.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = vp.rasterSize;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = count;
    rendering.pColorAttachments = colors.data();
    rendering.pDepthAttachment = pass == Command::Resolve ? nullptr : &depth;
    vkCmdBeginRendering(cmd, &rendering);
    if (pass == Command::Resolve && !resolve) {
        // Standard misses resolve to zero. Depth-only inspection also has
        // no material consumers. Preserve the graph's defined attachments.
        vkCmdEndRendering(cmd);
        return;
    }
    const VkViewport viewport{0, 0, float(vp.rasterSize.width), float(vp.rasterSize.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
    if (materials.set) {
        const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.deferred.set, frame.rays.set};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, trace ? 4 : deferredLayout ? 3 : 2, sets, 0, nullptr);
        const SceneViewConstants constants{frame.camera, {view.eye, view.time}};
        vkCmdPushConstants(cmd, sceneLayout, shaderStages, 0, sizeof(constants), &constants);
    }
    if (forward && lighting) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lighting);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (pass == Command::Resolve || light) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, light ? lighting : resolve);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        if (!light || debug != DebugView::Lit) {
            vkCmdEndRendering(cmd);
            return;
        }
        if (detail) detail->lightingPart(cmd,Part::Unordered);
    }

    constexpr VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.handle, &offset);
    vkCmdBindIndexBuffer(cmd, indices.handle, 0, VK_INDEX_TYPE_UINT32);
    // Opaque draws populate IDs or the G-buffer. Blended draws run after
    // lighting with the original camera depth bound read-only.
    auto include = [&](bool alphaBlend) { return forward || alphaBlend == light; };
    const bool pull=device.pullRasterUVs;
    const auto submit=[&](const Draw& draw,uint32_t instance) {
        if (pull) vkCmdDraw(cmd,draw.mesh.indexCount,1,draw.mesh.firstIndex,instance);
        else vkCmdDrawIndexed(cmd,draw.mesh.indexCount,1,draw.mesh.firstIndex,0,instance);
    };
    std::array<uint32_t,2> currentDraw{UINT32_MAX,0};
    VkPipeline current{};
    auto bind = [&](bool alphaBlend,uint32_t material,const Draw& packet,
                    const DrawPrograms* component=nullptr,uint32_t channel=0) {
        const auto& programs=component ? *component : alphaBlend ? blended :
                             (ids && packet.masked) ? cutoutVisibility : scene;
        const auto pipeline=programs[elementWidth(packet.topology)-1];
        if (current != pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            current = pipeline;
        }
        const std::array draw{material,channel | (uint32_t(packet.topology)<<2)};
        if (materials.set && (!ids || alphaBlend) && currentDraw!=draw) {
            currentDraw=draw;
            vkCmdPushConstants(cmd, sceneLayout, shaderStages, sizeof(SceneViewConstants),
                               sizeof(currentDraw),currentDraw.data());
        }
    };
    if (indirect) {
        for (size_t i = 0; i < frame.indirect.groups.size(); ++i) {
            const auto& group = frame.indirect.groups[i];
            if (!include(group.blended != 0) || draws[group.first].ordered()) continue;
            bind(group.blended != 0, group.material, draws[group.first]);
            frame.indirect.draw(cmd, i, pull);
        }
    } else {
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            if (draw.hidden || !include(draw.alphaBlend) || draw.ordered()) continue;
            bind(draw.alphaBlend, draw.materialIndex, draw);
            if (!materials.set) {
                const auto& q = draw.rotation;
                const ObjectConstants data{frame.camera, {q.x, q.y, q.z, q.w}, {draw.position, draw.scale},
                                           {view.eye, view.time}, draw.material};
                vkCmdPushConstants(cmd, sceneLayout, shaderStages, 0, sizeof(data), &data);
            }
            submit(draw,ids ? static_cast<uint32_t>(i) : draw.instanceSlot);
        }
    }
    // Draw sorted dielectric sheets and ordinary transparent primitives
    // together after the host surfaces and decals.
    // Atomic indirect compaction cannot guarantee this compositing order.
    if (include(true) && !frame.panes.empty()) {
        if (device.faults.checkpoints()) device.faults.mark(cmd,"cosmic.orderedOverlay");
        for (auto i : frame.panes) {
            const auto& draw = draws[i];
            if (rough(i)) {
                if (detail) detail->lightingPart(cmd,Part::Backdrop);
                // Preserve compositing order, including panes and alpha
                // layers between rough surfaces. Snapshot before any of the
                // three channel writes so they share exactly the same input.
                using Access=rg::Access;
                vkCmdEndRendering(cmd);
                vk::prepareSample(cmd,targets.hdr.handle,0,Access::ColorWrite,Access::CopySource);
                vk::prepareSample(cmd,targets.backdrop.handle,0,Access::Sampled,Access::CopyDestination);
                VkImageCopy copy{};
                copy.srcSubresource=copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                copy.extent={vp.rasterSize.width,vp.rasterSize.height,1};
                vkCmdCopyImage(cmd,targets.hdr.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               targets.backdrop.handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
                vk::prepareSample(cmd,targets.backdrop.handle,0,Access::CopyDestination,Access::Sampled);
                vk::prepareSample(cmd,targets.hdr.handle,0,Access::CopySource,Access::ColorWrite);
                if (targets.msaa.handle)
                    vk::prepareSample(cmd,targets.msaa.handle,0,Access::ColorWrite,Access::ColorWrite);
                if (forward)
                    vk::prepareSample(cmd,targets.depth.handle,0,Access::DepthWrite,Access::DepthWrite,
                                      VK_IMAGE_ASPECT_DEPTH_BIT);
                color.loadOp=depth.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
                vkCmdBeginRendering(cmd,&rendering);
            }
            if (detail) detail->lightingPart(cmd,draw.transmission ? Part::Transmission :
                                              draw.pane ? Part::Pane : Part::Alpha);
            vk::OverlayBands bands{};
            if (world && trace && !software && draw.surface() &&
                vk::OverlayBands::candidate(vp.rasterSize,draw.mesh.indexCount)) {
                const auto clip = frame.camera * world->records()[draw.instanceSlot].world;
                const auto& box = world->primitive(draw.primitiveIndex).bounds;
                const auto region = visibility::overlayRegion(clip,clip,{&box,1},
                    {1.f/vp.rasterSize.width,1.f/vp.rasterSize.height});
                bands = vk::OverlayBands::plan(vp.rasterSize,region,draw.mesh.indexCount);
            }
            const auto ordered = [&] {
                if (!bands) return submit(draw,draw.instanceSlot);
                bands.visit(vp.rasterSize,[&](const VkRect2D& area) {
                    vkCmdSetScissor(cmd,0,1,&area);
                    submit(draw,draw.instanceSlot);
                });
                vkCmdSetScissor(cmd,0,1,&rendering.renderArea);
            };
            if (draw.transmission) {
                // Dual-source blending supplies all three destination factors.
                // A single-source pipeline can only share a neutral factor.
                // Check this draw's pose in the scene table, then check
                // dispersion and tint in the current native layer directory.
                if (combineTransmission && world &&
                    vk::NativeTexturePlan::unposedMaterial(draw.materialIndex,world->materials().size(),
                                                         world->materialPoses().size()) &&
                    materials.combineTransmission(uint32_t(draw.material.x),dualTransmission)) {
                    bind(true,draw.materialIndex,draw,&transmission[0],1u);
                    constexpr VkColorComponentFlags rgb=VK_COLOR_COMPONENT_R_BIT |
                        VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
                    device.setColorWriteMask(cmd,0,1,&rgb);
                    ordered();
                    continue;
                }
                for (uint32_t channel=0;channel<transmission.size();++channel) {
                    bind(true,draw.materialIndex,draw,&transmission[device.setColorWriteMask ? 0u : channel],channel);
                    if (device.setColorWriteMask) {
                        const VkColorComponentFlags mask=VK_COLOR_COMPONENT_R_BIT<<channel;
                        device.setColorWriteMask(cmd,0,1,&mask);
                    }
                    ordered();
                }
                continue;
            }
            bind(true,draw.materialIndex,draw);
            ordered();
        }
    }
    vkCmdEndRendering(cmd);
}

void Renderer::Impl::prepareLayers(const ViewportState& vp, Frame& frame, const View& view) const {
    frame.displayArea = displayRectangle(view,vp.extent);
    frame.layers.clear();
    for (const auto& layer : view.layers) {
        const auto& source = lookup(layer.source);
        if (&source == &vp) throw std::invalid_argument("A viewport cannot sample itself");
        const auto& input = source.frames[1-source.nextFrame];
        if (!published(source))
            throw std::invalid_argument("Viewport layer needs a rendered image");
        const auto rect = layerRectangle(layer,vp.extent);
        const glm::vec2 size(rect.extent.width,rect.extent.height);
        const bool gamma = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM;
        frame.layers.push_back({input.published,rect,{size,layer.border,uint32_t(gamma),layer.color,0}});
    }
}

void Renderer::Impl::composite(const ViewportState& vp, Frame& frame, const BackBuffer& output, const View& view,bool timed) {
    auto cmd = frame.cmd;
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = output.view;
    color.imageLayout = colorLayout;
    color.loadOp = view.viewport==glm::vec4(0,0,1,1) ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.clearValue.color.float32[3] = 1.f;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = vp.extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &rendering);
    const auto& displayArea = frame.displayArea;
    const VkViewport viewport{float(displayArea.offset.x),float(displayArea.offset.y),
                              float(displayArea.extent.width),float(displayArea.extent.height),0,1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &displayArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, frame.display->handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, postLayout, 0, 1, &frame.sampledColor, 0, nullptr);
    const bool manualGamma = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM;
    const float outputAspect=float(vp.extent.width)/float(vp.extent.height);
    const float aspect=view.cameraAspect(outputAspect);
    // Keep the 16-byte custom display ABI. The built-in forward path also
    // receives the signed gate aspect and axial far distance for depth AO.
    const float halfHeight=!materials.set ? 0.f :
        customDisplay && view.orthographicHeight>0 ? std::tan(view.verticalFovRadians*.5f) : view.imageHalfHeight(outputAspect);
    const DisplayConstants display{{1.f / vp.extent.width, 1.f / vp.extent.height}, manualGamma, halfHeight,
                                    view.toneMap, colorChart, materials.set ? 1.f : std::exp2(view.lighting.compensation),
                                    view.orthographicHeight>0 ? -aspect : aspect,view.farClip};
    vkCmdPushConstants(cmd, postLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(display), &display);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    if (!frame.layers.empty())
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layerPipeline);
    for (const auto& layer : frame.layers) {
        const auto& area = layer.rect;
        const VkViewport region{float(area.offset.x),float(area.offset.y),float(area.extent.width),
                                float(area.extent.height),0,1};
        vkCmdSetViewport(cmd,0,1,&region);
        vkCmdSetScissor(cmd,0,1,&area);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,postLayout,0,1,&layer.set,0,nullptr);
        vkCmdPushConstants(cmd,postLayout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(LayerConstants),&layer.constants);
        vkCmdDraw(cmd,3,1,0,0);
    }
    if (frame.canvas.count) {
        const bool measure=timed && view.canvas && view.canvas->transfer;
        if (measure) frame.profiler.canvasStart(cmd);
        canvas.record(cmd,frame.canvas,vp.extent,manualGamma);
        if (measure) frame.profiler.canvasEnd(cmd);
    }
    vkCmdEndRendering(cmd);
}

void Renderer::Impl::record(ViewportState& vp, Frame& frame, const BackBuffer& output, const View& view,
                            std::span<const Draw> draws, const RenderScene* world, const vk::FrameGraph& compiled,
                            const streaming::TextureQueue::Chunk& upload, bool timed, bool historyOnly) {
    using Command = vk::FrameGraph::Command;
    const auto& plan = compiled.plan();
    frame.display = post;
    auto cmd = frame.cmd;
    if (timed) frame.profiler.begin(cmd,plan);
    compiled.beginScratch(cmd,frame.targets);
    if (frame.targets.backdrop.handle)
        vk::prepareSample(cmd,frame.targets.backdrop.handle,0,rg::Access::Undefined);
    if (vp.offscreen && !frame.outputReady)
        vk::prepareSample(cmd,frame.targets.texture.handle,0,rg::Access::Undefined);
    const auto& targets = frame.targets.ao;
    if (effect && !vp.historyReady) {
        for (auto& slot : vp.frames)
            vk::prepareSample(cmd,slot.targets.effect.handle,0,rg::Access::Undefined);
    }
    if (!vp.reference && effects.fog && !vp.historyReady) {
        for (auto& slot : vp.frames)
            vk::prepareSample(cmd, slot.targets.volume.scattering.handle, 0, rg::Access::Undefined, rg::Access::ShaderSample);
    }
    if (!vp.reference && temporal && !vp.historyReady) {
        for (auto& slot : vp.frames) {
            vk::prepareSample(cmd, slot.targets.resolved.handle, 0, rg::Access::Undefined);
            if (vp.upscale())
                vk::prepareSample(cmd,slot.targets.scaleState.handle,0,rg::Access::Undefined);
        }
    }
    if (!vp.reference && filter && !vp.historyReady) {
        // The graph imports both slots in sampled layout. The first
        // transition must also reach compute before the first classifier.
        for (auto& slot : vp.frames) {
            const auto& history=slot.targets.light.history;
            for (size_t i=0;i<history.size();++i)
                vk::prepareSample(cmd, history[i].handle, 0, rg::Access::Undefined,compiled.lightHistoryAccess(i));
        }
    }
    if (vp.reference && !vp.historyReady) {
        for (auto& slot : vp.frames)
            vk::prepareSample(cmd,slot.targets.hdr.handle,0,rg::Access::Undefined,
                              software ? rg::Access::ShaderSample : rg::Access::Sampled);
    }
    if (!vp.reference && ao.temporal && !vp.historyReady) {
        static_assert(std::tuple_size_v<decltype(vp.frames)> == 2);
        ao.initializeHistory(cmd, targets.history, vp.frames[1 - vp.nextFrame].targets.ao.history);
    }
    auto ambientPass = [&](VkPipeline pipeline, const vk::Image& output) {
        ao.draw(cmd, vp.rasterSize, sceneLayout, frame.deferred.set, view, frame.phase % 64, pipeline, output.view);
    };
    const bool labels = device.beginLabel && device.endLabel;
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const auto& step = plan.steps[i];
        if (device.faults.checkpoints()) device.faults.mark(cmd,step.name);
        if (labels) {
            VkDebugUtilsLabelEXT label{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
            label.pLabelName = step.name.c_str();
            device.beginLabel(cmd, &label);
        }
        compiled.synchronize(cmd, step, frame.targets, materials.shadowImage(), output.image,
                             {pixels.handle, frame.indirect.commands.handle, frame.indirect.readback.handle,
                              cache.surfaceBuffer(), frame.sharedTransport ? cache.previous() : cache.output(),
                              frame.sharedTransport ? cache.output() : cache.previous(), cache.mediumBuffer(),
                              frame.cameraPasses.meter.histogram.handle, frame.cameraPasses.meter.result.handle, vp.frames[1-vp.nextFrame].cameraPasses.meter.result.handle,
                              materials.sky().coefficients.handle,frame.pick.readback.handle,
                              frame.pick.ids.handle,frame.pick.depth.handle,frame.feedback.readback.handle,voxels.data(),frame.particles.sprites.handle});
        switch (compiled.command(step)) {
        case Command::Pick:
            picking.record(cmd,frame.pick,sceneLayout,materials.set,frame.sceneData.set,vertices.handle,indices.handle,draws);
            break;
        case Command::CopyPick:
            frame.pick.copy(cmd);
            break;
        case Command::UploadPose:
            poses.record(cmd,frame.pose,vertices.handle,tracing.softwareWorld());
            break;
        case Command::Atmosphere:
            materials.sky().record(cmd,view.lighting.daylight,vp.reference,view.resetTransport,
                                   cloudFocus(view.eye,view.lighting.daylight));
            break;
        case Command::Shadow:
            materials.recordShadow(cmd, vertices.handle, indices.handle, draws, sceneLayout, frame.sceneData.set);
            break;
        case Command::Voxelize:
            voxels.capture(cmd,materials.set,frame.sceneData.set,frame.voxelPlan,draws,materials.workingLayers());
            break;
        case Command::VoxelLighting:
            voxels.illuminate(cmd,materials.set,frame.sceneData.set,frame.voxelPlan,!trace);
            break;
        case Command::RayScene:
            tracing.record(device, cmd, frame.rays);
            break;
        case Command::Gather: case Command::DirectLight: case Command::ReprojectLight:
        case Command::Blur1: case Command::Blur2: case Command::Blur4: case Command::Blur8: {
            const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.deferred.set, frame.rays.set};
            const auto operation = vk::FilterStep(uint32_t(compiled.command(step)) - uint32_t(Command::Gather));
            filter.record(cmd, operation, sceneLayout, vp.rasterSize, frame.targets.light, frame.camera, view, sets,
                          vp.gatherWork.handle,frame.surfaces.sunCells,frame.surfaces.fullMaterials,
                          timed && graphics.requested.pipelineStatistics ? &frame.profiler : nullptr);
            break;
        }
        case Command::MediumTransport: {
            const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.deferred.set, frame.rays.set};
            cache.recordMedium(cmd, sets);
            break;
        }
        case Command::SurfaceCapture:
        case Command::SurfaceLookup:
        case Command::SurfaceTransport: {
            using Pass = vk::SurfaceCache::Pass;
            const auto operation = compiled.command(step);
            const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.deferred.set, frame.rays.set};
            cache.record(cmd, frame.surfaces, sets, operation == Command::SurfaceCapture ? Pass::Capture :
                                                   operation == Command::SurfaceLookup ? Pass::Lookup : Pass::Transport);
            break;
        }
        case Command::TracePaths: {
            const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.deferred.set, frame.rays.set};
            pathTracer.record(cmd, sceneLayout, vp.extent, frame.targets.hdr.view, frame.camera, view, sets, vp.path);
            break;
        }
        case Command::TextureFeedback:
            feedback.record(cmd,frame.feedback,frame.sceneData.set,frame.deferred.set,frame.camera);
            break;
        case Command::Cull:
            frame.indirect.dispatch(cmd, culling, device.indirect.maxDispatchX);
            break;
        case Command::Scene:
        case Command::Visibility:
        case Command::Resolve:
        case Command::GBuffer:
        case Command::Lighting: {
            const auto pass=compiled.command(step);
            auto* detail=timed && graphics.requested.pipelineStatistics && pass==Command::Lighting &&
                debug==DebugView::Lit ? frame.profiler.startLighting(i) : nullptr;
            drawScene(vp, frame, view, draws, world, compiled.indirect(), pass, detail);
            break;
        }
        case Command::DepthPyramid:
            ao.build(cmd,vp.rasterSize,targets,frame.camera,view.camera().projection);
            break;
        case Command::Horizons:
            ambientPass(ao.horizons, targets.raw);
            break;
        case Command::Spatial:
            ambientPass(ao.filter, targets.spatial);
            break;
        case Command::Temporal:
            ambientPass(ao.temporal, targets.history);
            break;
        case Command::FogBounds: case Command::Scatter: case Command::Integrate: case Command::ApplyFog: {
            const VkDescriptorSet sets[] = {materials.set, frame.sceneData.set, frame.cameraPasses.fogSet, frame.rays.set};
            const auto operation = uint32_t(compiled.command(step)) - uint32_t(Command::FogBounds);
            effects.fog.record(cmd, operation, {sets, trace ? 4u : 3u}, vp.rasterSize, frame.targets.volume, view, debug);
            break;
        }
        case Command::DecalHistory:
            decalHistory.record(cmd,sceneLayout,frame.sceneData.set,vertices.handle,indices.handle,
                                frame.camera,vp.rasterSize,frame.targets,frame.decals);
            break;
        case Command::Antialias:
            temporal.record(cmd, frame.resolveColor, frame.targets, vp.extent, vp.rasterSize,
                            frame.camera, vp.previousCamera, frame.phase, frame.gain, frame.stationary, frame.sceneMotion, frame.solarTravel,
                            frame.overlayRegion, !frame.decals.empty(), !frame.textureAges ? 0.f : view.waitForTextures ? 1.f :
                            std::clamp(1.f-std::exp2(-view.deltaSeconds/.078f),.15f,.45f));
            break;
        case Command::ParticleMotion:
            particles->simulate(cmd,frame.particles);
            break;
        case Command::ParticleDraw:
            particles->draw(cmd,frame.particles,frame.targets,vp.extent);
            break;
        case Command::ParticleResolve:
            particles->composite(cmd,frame.particles,frame.targets,vp.extent);
            break;
        case Command::PupilBounds: case Command::PupilNear: case Command::PupilFar: case Command::PupilResolve:
            effects.defocus.record(cmd,frame.cameraPasses.pupilSet,uint32_t(compiled.command(step))-uint32_t(Command::PupilBounds),
                           vp.extent,frame.targets.defocus,view);
            break;
        case Command::MotionBounds: case Command::MotionDilate: case Command::MotionResolve:
            effects.motion.record(cmd,frame.cameraPasses.shutterSet,uint32_t(compiled.command(step))-uint32_t(Command::MotionBounds),
                          vp.extent,frame.targets.motion,view,frame.sweep);
            break;
        case Command::Inspect:
            frame.indirect.copyResults(cmd);
            break;
        case Command::ResetMeter: case Command::Meter: case Command::Adapt:
            effects.metering.record(cmd, frame.cameraPasses.meter, uint32_t(compiled.command(step)) - uint32_t(Command::ResetMeter),
                            vp.extent, view, frame.phase == (view.exposure ? view.exposure->index : 0u));
            break;
        // Keep one storage plan, all layout transitions and the meter
        // above. The frame pass reads the lens and advances its own history
        // for every sample, even when there is no immediate display.
        case Command::ExposureGrid:
            if (!historyOnly || effect)
                effects.exposureGrid.record(cmd,frame.cameraPasses.gridSets,compiled.gridIndex(step),vp.extent,frame.targets.optics.grid);
            break;
        case Command::Optical:
            if (!historyOnly || effect)
                effects.optics.record(cmd, frame.cameraPasses.optical, frame.targets.optics, compiled.opticalIndex(step), view, !vp.reference && bool(temporal));
            break;
        case Command::FrameEffect:
            effect->record(cmd,frame.effectIndex,frame.targets.effect.view,vp.extent,view,frame.phase!=0);
            break;
        case Command::Display:
            if (!historyOnly)
                composite(vp, frame, output, view,timed);
            break;
        case Command::CaptureLinear:
        case Command::Capture: {
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {vp.extent.width, vp.extent.height, 1};
            const auto& linear = captureLens ? frame.targets.displaySource() : frame.targets.linearSource();
            const auto source = compiled.command(step) == Command::CaptureLinear ? linear.handle : output.image;
            vkCmdCopyImageToBuffer(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixels.handle, 1, &copy);
            break;
        }
        case Command::TextureUpload:
            if (upload) materials.upload(cmd,frame.textureUpload.handle,upload);
            break;
        case Command::Finish:
            break; // The graph transitions the image and makes readback visible to the host.
        }
        if (labels) device.endLabel(cmd);
        if (timed) frame.profiler.mark(cmd, i + 1);
    }
}

void Renderer::Impl::save(const ViewportState& vp, const char* filename, Capture type, const View& view, const Frame& frame) {
    float meteredGain = 1.f;
    if (effects.metering) {
        const auto exposure = frame.cameraPasses.meter.read(device);
        std::cout << "Meter EV100 " << exposure.x << ", target " << exposure.y << ", gain " << exposure.z << '\n';
        if (captureLens) meteredGain = exposure.z;
    }
    check(vmaInvalidateAllocation(device.allocator, pixels.allocation, 0, VK_WHOLE_SIZE), "Read back frame");
    if (type == Capture::Linear) {
        const bool fullPrecision = captureFloat(vp);
        const auto size = size_t(vp.extent.width) * vp.extent.height * (fullPrecision ? 16 : 8);
        const auto& light = view.lighting;
        const float gain = materials.set && debug == DebugView::Lit ?
            meteredGain * std::exp2(light.compensation - light.ev100) / 1.2f : 1.f;
        saveLinearEXR(filename, vp.extent.width, vp.extent.height, fullPrecision,
                      {static_cast<const std::byte*>(pixels.mapped), size}, gain,
                      {vp.stats.pathSamples, pathTracer.settings.seed, pathTracer.settings.firstSample,
                       view.exposure ? view.exposure->index+1 : 0u});
        std::cout << "Saved linear RGB " << filename << '\n';
        return;
    }
    const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    auto* surface = SDL_CreateSurfaceFrom(int(vp.extent.width), int(vp.extent.height),
        bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32, pixels.mapped, int(vp.extent.width * 4));
    if (!surface)
        throw std::runtime_error(SDL_GetError());
    const bool saved = SDL_SavePNG(surface, filename);
    SDL_DestroySurface(surface);
    if (!saved)
        throw std::runtime_error(SDL_GetError());
    std::cout << "Saved " << filename << '\n';
}

void Renderer::Impl::validate(const ViewportState& vp, const View& view, std::span<const Draw> draws,
                              const RenderScene* world, size_t priorPicks) const {
    device.faults.requireActive();
    if (pendingPresent)
        throw std::runtime_error("Previous frame failed after image acquisition. Recreate the renderer.");
    if (!view.particles.empty()) {
        if (!world) throw std::invalid_argument("Particles require a scene with camera depth");
        vk::ParticlePass::validate(view.particles);
    }
    if (!view.camera().valid()) throw std::invalid_argument("Invalid camera pose, projection or up vector");
    (void)displayRectangle(view,vp.offscreen ? vp.requested : VkExtent2D{});
    if (!std::isfinite(view.time) || !(view.deltaSeconds >= 0 && std::isfinite(view.deltaSeconds)))
        throw std::invalid_argument("Invalid frame time or duration");
    if (view.toneMap > ToneMap::Neutral) throw std::invalid_argument("Invalid display transform");
    if (bool(materials.set) != bool(world))
        throw std::invalid_argument("Textured pipelines require a RenderScene and procedural pipelines require draws");
    if (view.pick) {
        if (!world || !supportsPicking) throw std::invalid_argument("Picking requires a supported textured scene");
        graphics.picks.validate(*view.pick,priorPicks);
    }
    if (materialCheck && world && checkedScene != world->id()) {
        materialCheck(world->materials(),materials.layerCount);
        // A controller row covers the fixed socket transforms followed
        // by any independent placements in the texture expression.
        const auto counts=materials.placementCounts();
        const auto materialPoses=world->materialPoses();
        const auto posedMaterials=world->materials().last(materialPoses.size());
        if (!counts.empty()) for (size_t i=0;i<materialPoses.size();++i) {
            const auto source=uint32_t(posedMaterials[i].parameters.x);
            if (source>=counts.size() || materialPoses[i].transforms.size()<counts[source])
                throw std::invalid_argument("Incomplete UV placement table for animated material");
        }
        for (const auto& layer : world->materials()) {
            if (layer.lightingLayer > materials.lightingCount || layer.reflectanceLayer > materials.lightingCount)
                throw std::invalid_argument("Auxiliary material layer is outside the geometry library");
            if ((layer.animatedCutoff || layer.alphaCutoff>0) && !(device.attributeFlags&64u))
                throw std::invalid_argument("Alpha tests were disabled at renderer creation");
            if (layer.frontOnly && !(device.attributeFlags&128u))
                throw std::invalid_argument("Single-sided materials were disabled at renderer creation");
        }
    }
    if (materials.stream && world)
        materials.stream->validate(checkedScene != world->id() ? world->materials() : std::span<const SceneMaterial>{},view.textures);
    if (world && library != world->geometryKey())
        throw std::invalid_argument("Scene is bound to another geometry library");
    if (world && !view.lighting.points.empty() && view.lighting.emitterScene &&
        (view.lighting.emitterScene != world->id() || view.lighting.emitterRevision != world->emissionRevision()))
        throw std::invalid_argument("Mesh lights are stale, rebuild them from the current scene");
    for (const auto& source:view.lighting.points) {
        if (source.projectionMaterial!=UINT32_MAX && (!world || source.projectionMaterial>=world->materials().size()))
            throw std::invalid_argument("A light refers to a missing projection material");
        if (source.emitterMaterial!=UINT32_MAX &&
            (!world || source.emitterMaterial>=world->materials().size() ||
             !world->materials()[source.emitterMaterial].emissive))
            throw std::invalid_argument("A mesh light refers to a missing emitter material");
    }
    if (device.localLights != LocalLights::Mixed) {
        const bool mesh = device.localLights == LocalLights::Meshes;
        if (std::ranges::any_of(view.lighting.points,[mesh](const PointLight& light) { return mesh != bool(light.mesh.count); }))
            throw std::invalid_argument("Local light shape differs from the pipeline specialization");
    }
    if (world && !device.thinSheets && std::ranges::any_of(draws,&Draw::thinSheet))
        throw std::invalid_argument("Thin sheets were disabled at renderer creation");
    if (world && device.opaqueQueries && std::ranges::any_of(draws,&Draw::masked))
        throw std::invalid_argument("Opaque-only ray pipelines cannot render masked materials");
    if (world && materials.shadowImage() && !materials.cutoutShadow && std::ranges::any_of(draws,[](const Draw& draw) {
            return draw.masked && draw.castShadow;
        }))
        throw std::invalid_argument("Masked shadow casters require cutout shaders");
    if (!materials.sky().shadow.handle && view.lighting.daylight.atmosphere.clouds.coverage != 0)
        throw std::invalid_argument("Cloud coverage requires a renderer with weather resources");
    if (bool(materials.sky()) != view.lighting.daylight.atmosphere.enabled)
        throw std::invalid_argument("Daylight atmosphere must match the renderer sky option");
    vk::Volumetrics::validate(view.fog);
    vk::ExposureMotion::validate(view.shutter);
    if (view.exposure && (!vp.reference || view.shutter.fraction != 0 || view.shutter.previous))
        throw std::invalid_argument("An explicit exposure supplies its own path-traced camera samples");
    if (!effects.motion && !vp.reference && view.shutter.fraction != 0)
        throw std::invalid_argument("Enable motion blur before specifying a nonzero shutter fraction");
    if (effects.defocus || vp.reference) photography::validate(view.apertureRadius,view.focusDistance,view.iris);
    if (view.lens.localExposure != 0 && !effects.exposureGrid)
        throw std::invalid_argument("Enable local exposure before specifying a nonzero strength");
    if (effects.optics) {
        vk::Optics::validate(view.lens);
        if (view.orthographicHeight>0 && !(view.focusDistance>0 && std::isfinite(view.focusDistance)))
            throw std::invalid_argument("A parallel lens requires a positive focus distance");
    }
    if (effects.metering) vk::Metering::validate(view.meter, view.deltaSeconds);
    if (!effects.fog && view.fog.extinction > 0 && !vp.reference)
        throw std::invalid_argument("Enable volumetrics before setting positive extinction");
    if (!(view.lighting.ev100 >= -10 && view.lighting.ev100 <= 30 && std::abs(view.lighting.compensation) <= 16))
        throw std::invalid_argument("Invalid camera exposure or illuminance");
}

namespace {
// Spans for the extra sources borrow scene-owned storage only until the
// current submission has uploaded them. Leave the caller's view untouched.
const View& litView(const View& input,RenderScene* scene,std::optional<View>& storage) {
    if (!scene || !scene->materialLights()) return input;
    auto& output=storage.emplace(input);
    scene->materialLights()->bind(*scene,output.lighting);
    return output;
}
} // namespace

bool Renderer::Impl::render(ViewportState& vp, const View& request, std::span<const Draw> draws,
                            RenderScene* world, FrameDelivery delivery, CameraBatch* batch) {
    auto& [capture,outputPixels,outputExposure,mapped,historyOnly,reserveSlot] = delivery;
    using Clock = std::chrono::steady_clock;
    auto observation = trace::ticket();
    const bool timed = profile || timings(vp) || ((observation || graphics.requested.pipelineStatistics) && device.timestampBits);
    auto last = timed ? Clock::now() : Clock::time_point{};
    HostTimings host;
    auto stamp = [&](double& interval) {
        if (!timed) return;
        const auto now = Clock::now();
        interval = std::chrono::duration<double,std::milli>(now-last).count();
        last = now;
    };
    std::optional<View> withLights;
    const auto& view=litView(request,world,withLights);
    if (!batch) validate(vp,view,draws,world);
    if (pendingOverlay && world && !vp.reference && pendingOverlay->checkedScene!=world->id()) {
        // A RenderScene's material table is immutable. Check each new
        // table before acquiring an image, including a return from reference
        // mode. A failed compilation leaves the retained program reusable.
        if (std::ranges::any_of(world->materials(),&SceneMaterial::usesBlendPipeline)) {
            vk::PipelineBatch compile(device);
            // A later table can bind alpha to a point, line or triangle.
            // Stage every supported topology before publishing any of them.
            DrawPrograms staged{};
            for (uint32_t slot=0;slot<scene.size();++slot)
                if (scene[slot])
                    compile.graphics(staged[slot],sceneLayout,device.cameraFormat,
                        {pendingOverlay->vertex,pendingOverlay->fragment},
                        path==RenderPath::Forward ? vk::Raster::Blended : vk::Raster::Overlay,
                        {},{},vk::listTopology(slot+1));
            try {
                compile.finish(1,profile);
            } catch (...) {
                for (auto program:staged) vkDestroyPipeline(gpu,program,nullptr);
                throw;
            }
            blended=staged;
            pendingOverlay.reset();
        } else pendingOverlay->checkedScene=world->id();
    }
    // Give the old queue work the first new frame to finish. Reclaim it
    // before resolving any newer timing samples or reusing another slot.
    if (retiring && serial!=retiring->serial) collectRetirement();
    device.faults.begin(serial+1,vp.handle.id,vp.reference,
                        !trace ? RayMode::Off : software ? RayMode::Software : RayMode::Hardware);
    const bool shared = batch && batch->transported && !vp.reference;
    using Sun = vk::FrameGraph::Sun;
    const auto& daylight=view.lighting.daylight;
    const auto focus=lightFocus(view.eye,daylight.shadowDistance,4096);
    const auto volume=voxels ? lightFocus(view.eye,daylight.indirectDistance,32) : glm::vec4{};
    Sun sun = Sun::Absent;
    if (world && !vp.reference) {
        if (voxels && voxels.reserveLights(view.lighting.points.size(),!trace,materials.set))
            shadowScene = 0;
        if (!materials.shadowImage()) sun = Sun::Traced;
        else if (!shadowScene) sun = Sun::Build;
        else if (shadowScene != world->id() || shadowRevision != world->shadowRevision() ||
                 (voxels && voxelTopology != world->topologyRevision()) ||
                 shadowDirection != daylight.direction || shadowRegion!=focus || voxelRegion!=volume)
            sun = Sun::Refresh;
        else if (voxels && (!batch || !batch->volumeReady) &&
                 (view.resetTransport || voxels.needsSettle() || voxels.lampsChanged(view.lighting)))
            sun = Sun::Relight;
        else sun = Sun::Cached;
    }
    using Visibility = vk::FrameGraph::Visibility;
    auto mode = Visibility::Direct;
    if (world && !vp.reference && culling.supports(device, draws.size()))
        mode = culling.inspect() ? Visibility::Inspect : Visibility::Indirect;
    canRetain = false;
    auto type = outputPixels.empty() && !mapped ? Capture::None : Capture::Display;
    if (capture) {
        const std::string_view filename(capture);
        type = filename.size() >= 4 && SDL_strcasecmp(capture + filename.size() - 4, ".exr") == 0 ?
               Capture::Linear : Capture::Display;
    }
    const auto& compiled = graph(vp, type, sun, mode, view.pick.has_value(),shared,!view.particles.empty());
    if (!vp.offscreen && presentation.pending() && !refreshSurface()) return false;
    bool reset = !vp.matchesTargets() || vp.targetPlan->particles()!=compiled.particles();
    if (!reset && vp.targetPlan != &compiled) {
        for (auto& frame : vp.frames)
            if (!compiled.prepareStorage(frame.targets)) reset = true;
        if (!reset) vp.setTargetPlan(&compiled);
    }
    if (reset) {
        // A path switch or a change to aliasing requirements affects the
        // working images. Keep presentation and its semaphores intact.
        if (vp.targetPlan) {
            device.faults.check(vkDeviceWaitIdle(gpu), "Wait for old targets");
            resolveResults();
            releaseTargets(vp);
        }
        if (vp.offscreen) vp.extent = vp.requested;
        vp.rasterSize = vk::TemporalAA::rasterSize(vp.extent,vp.scale());
        try {
            allocateTargets(vp, compiled);
        } catch (...) {
            releaseTargets(vp);
            throw;
        }
        if (view.exposure && view.exposure->index) return false;
    }
    if (!vp.offscreen && type == Capture::Display && !canCapture)
        throw std::runtime_error("This surface does not support capture");
    if (type!=Capture::None) {
        const auto bytes = VkDeviceSize(vp.extent.width) * vp.extent.height *
                           (type == Capture::Display ? 4 : captureFloat(vp) ? 16 : 8);
        if (pixelCapacity < bytes) {
            device.destroy(pixels);
            pixelCapacity = 0;
            device.buffer(pixels, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
            pixelCapacity = bytes;
        }
    }

    if (!world || checkedScene != world->id() || checkedTopology != world->topologyRevision()) {
        for (const auto& draw : draws) {
            if (draw.mesh.firstIndex > indexCount || draw.mesh.indexCount > indexCount - draw.mesh.firstIndex)
                throw std::out_of_range("Mesh range exceeds uploaded indices");
            const auto width=elementWidth(draw.topology);
            if (!width || !scene[width-1] || !validElements(draw.topology,draw.mesh.indexCount))
                throw std::invalid_argument("Mesh does not match an uploaded primitive topology");
            if (draw.alphaBlend && !draw.transmission && !blended[width-1] && !pendingOverlay &&
                (path == RenderPath::Forward || debug == DebugView::Lit))
                throw std::invalid_argument("Blended draw requires a material pipeline");
            if (draw.transmission && !transmission.front()[width-1] && (path == RenderPath::Forward || debug == DebugView::Lit))
                throw std::invalid_argument("Transmission requires the RGB material pipeline");
            if (draw.transmission && (!(draw.material.x>=0 && draw.material.x<float(transmissionLayers.size())) ||
                transmissionLayers[uint32_t(draw.material.x)]==TransmissionLayer::None))
                throw std::invalid_argument("Transmission has no matching material layer");
        }
        if (world) {
            checkedScene = world->id();
            checkedTopology = world->topologyRevision();
            if (!vp.reference && culling.pipeline && !compiled.indirect() && !draws.empty())
                std::cout << "Draw packets exceed GPU storage limit, using direct submission\n";
        }
    }

    const auto slot = reserveSlot.value_or(vp.nextFrame);
    auto& frame = vp.frames[slot];
    stamp(host.setup);
    device.faults.check(vkWaitForFences(gpu, 1, &frame.completed, VK_TRUE, UINT64_MAX), "Wait for frame");
    frame.display.reset();
    cache.completeThrough(frame.submission);
    materials.collectPatch();
    stamp(host.wait);
    frame.profiler.resolve(device,profile,timings(vp));
    frame.indirect.resolve(device, culling);
    frame.pick.resolve(device);
    if (feedback && !vp.reference) {
        frame.feedback.resolve(device,vp.demand,*world,draws,materials.layerCount);
        frame.feedback.prepare(device,vp.rasterSize);
    }
    if (timed) frame.profiler.prepare(device,compiled.plan(),graphics.requested.pipelineStatistics,
                                     vp.gatherWork.handle!=VK_NULL_HANDLE);
    prepareLayers(vp,frame,view);
    frame.canvas.count=0;
    if (view.canvas) {
        auto* transfer=timed ? view.canvas->transfer : nullptr;
        const auto start=transfer ? Clock::now() : Clock::time_point{};
        canvas.prepare(device,frame.canvas,vp.extent,format,*view.canvas);
        if (transfer) {
            transfer->prepareMs=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            transfer->previousGpuMs=frame.profiler.previousCanvasMs();
        }
    }
    stamp(host.results);

    // Advance the queue once, on the last camera of a batch. All cameras
    // see a single material mapping. Keep it fixed across shutter samples.
    streaming::TextureQueue::Chunk upload;
    auto* stream = materials.stream.get();
    if (stream && (!view.exposure || !view.exposure->index) && (!batch || batch->uploadTarget == &vp)) {
        if (!batch) {
            stream->resetPriorities(!view.waitForTextures && !view.exposure);
            stream->observe(*world,view,vp.extent.width,vp.extent.height,vp.reference ? nullptr : &vp.demand);
            stream->select();
            if (view.waitForTextures || view.exposure) materials.preload();
        }
        upload = stream->stage();
        if (upload) {
            if (!frame.textureUpload.handle)
                device.buffer(frame.textureUpload,materials.stagingBytes(),VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            check(vmaCopyMemoryToAllocation(device.allocator,upload.bytes.data(),frame.textureUpload.allocation,
                                            0,upload.bytes.size()),"Stage streamed texture");
        }
    }
    const auto projection = visibility::camera(view, float(vp.extent.width) / float(vp.extent.height), deferredLayout != VK_NULL_HANDLE);
    frame.camera = projection;
    if (compiled.particles()) {
        if (!particles) {
            auto pass=std::make_unique<vk::ParticlePass>(device);
            pass->init(uint32_t(primary.frames.size())*(1u+graphics.requested.viewportCapacity));
            particles=std::move(pass);
        }
        particles->prepare(frame.particles,frame.effectIndex,frame.targets,view,projection);
    }
    // A skipped, moving frame means the shared previous transforms no
    // longer describe this camera's last image.
    const auto textureVersion = stream ? stream->stats().revision : geometryRevision;
    const bool sameTextures = vp.previousTextures == textureVersion;
    const bool history = world && !view.cut && vp.previousViewport == view.viewport &&
                         vp.previousPose.projection == view.camera().projection &&
                         ((stream && !vp.reference) || sameTextures) &&
                         vp.previousScene == world->id() &&
                         vp.previousWorldRevision == world->lastWorldRevision();
    frame.sharedTransport = shared;
    // Do not advance or reset the sequence if validation or acquisition
    // fails. Only an accepted queue submission publishes this view.
    frame.phase = history ? vp.phase : 0;
    frame.sweep = vk::ExposureMotion::prepare(view,vp.extent,deferredLayout != VK_NULL_HANDLE,!vp.reference && bool(temporal),
                                               vp.previousCamera,vp.previousPose.eye,frame.phase,vp.rasterSize,vp.upscale());
    if (vp.reference && frame.sweep.previous == frame.camera) frame.sweep.fraction = 0;
    if (!vp.reference && temporal)
        frame.camera = vk::TemporalAA::jitter(frame.camera,vk::TemporalAA::sample(frame.phase,vp.upscale()),vp.rasterSize);
    SceneStats pending{};
    pending.submissionId = serial+1;
    pending.viewPhase = frame.phase;
    if (!vp.reference) pending.submission = compiled.indirect() ? submissionMode(culling.mode) : Submission::Direct;
    vk::RayScene::MeshReservation rayMeshes{tracing,frame.rays};
    auto shadow = shadowProjection;
    if (world) {
        if (view.pick) {
            picking.init(device,sceneLayout,draws);
            frame.pick.prepare(device,vp.extent,view,*world,draws,geometryRevision,pending);
            frame.pick.metadata.viewport = vp.handle;
        }
        poses.prepare(device,frame.pose,*world,draws,tracing.softwareWorld());
        stamp(host.pose);
        visibility::orderPanes(frame.panes,draws,*world,frame.camera);
        // Culling binds the instance buffer separately. Its descriptor
        // must be rebound even when a later preparation step aborts.
        if (world->records().size() > frame.sceneData.instanceCapacity)
            frame.indirect.invalidate();
        const auto ages = vp.textureHistory.prepare(stream,vp.previousTextures,history && !vp.reference && deferredLayout);
        frame.textureAges = !ages.empty();
        frame.sceneData.update(device,*world,pending,stream,ages,materials.workingLayers());
        if (sun == Sun::Build || sun == Sun::Refresh)
            shadow = sunProjection(*world, daylight.direction,focus);
        if (voxels && (sun == Sun::Build || sun == Sun::Refresh || sun == Sun::Relight))
            frame.voxelPlan = voxels.prepare(*world,sun == Sun::Build,
                !view.resetTransport && shadowDirection == view.lighting.daylight.direction &&
                !voxels.lampsChanged(view.lighting),volume);
        uint64_t movedLights = 0;
        const bool lightHistory = deferredLayout && history && !vp.reference && !view.resetTransport &&
                                  vp.previousIllumination.tracks(view.lighting,&movedLights);
        frame.sceneData.updateLighting(device, view.lighting, frame.camera, materials.environment, shadow, view.fog,
                                       !trace && !device.rasterLightSamples, vp.previousIllumination, movedLights, view.camera());
        stamp(host.scene);
        if (deferredLayout) {
            const bool cameraMoved = history && projection != vp.previousProjection;
            const bool heldView = lightHistory && !movedLights && !cameraMoved;
            if (cache && !vp.reference) {
                if (shared) cache.reuse(device,frame.surfaces,frame.rays.set,*world,draws,view.lighting);
                else {
                    if (view.resetTransport) cache.restart();
                    cache.prepare(device, frame.surfaces, frame.rays.set, *world, draws, view.lighting, view.fog,
                                  stream, movedLights ? &vp.previousIllumination : nullptr, heldView);
                    if (batch) batch->iteration = cache.iteration();
                }
                if (filter) filter.prepare(device,sceneLayout,frame.surfaces.fullMaterials,
                                           view.lighting.film.coverage>0,graphics.requested.pipelineWorkers);
            }
            // A direct or voxel-lit camera still has object velocity.
            // Keep its reprojection independent of surface GI availability.
            const bool changed = vp.previousWorldRevision != world->worldRevision();
            const bool moving = !vp.reference && (cache ? cache.trackingMotion() :
                motionVectors && history && changed && world->motionHistoryValid());
            // Standard decals invalidate their own final color. Keep the
            // conservative reset for other overlay projections or devices
            // without a blendable, sampleable age target.
            const bool overlayChange = temporal && !sameTextures && stream && std::ranges::any_of(draws,[&](const Draw& draw) {
                if (draw.hidden || !draw.alphaBlend || draw.pane || (draw.decal && decalHistory)) return false;
                const auto layer = uint32_t(world->materials()[draw.materialIndex].parameters.x);
                return stream->changedSince(layer,vp.previousTextures);
            });
            const bool compatible = history && !overlayChange && (moving || !changed) &&
                                    lightHistory && view.fog == vp.previousFog;
            frame.gain = compatible ? std::exp2(view.lighting.compensation - view.lighting.ev100 - vp.previousExposure) : 0.f;
            // Exact scene, pose and lighting agreement allows linear subpixel
            // integration. Moving clouds can keep lighting history but the
            // color must still react to changing highlights and shadows.
            const auto& clouds = view.lighting.daylight.atmosphere.clouds;
            // In direct raster lighting only, a remote lamp cannot change
            // any sample. Fog, voxels and traced paths can see past the view.
            const glm::vec2 raster(vp.rasterSize.width,vp.rasterSize.height);
            const bool remote = compatible && !cameraMoved && movedLights && temporal && !trace && !voxels &&
                                view.fog.extinction == 0 &&
                                !visibility::lightingChange(projection,1.f/raster,
                                                            movedLights,vp.previousIllumination.local,view.lighting.points);
            const bool fixed = compatible && (heldView || remote) &&
                               (!view.lighting.daylight.moving || vp.previousIllumination.matches(view.lighting)) &&
                               !(clouds.moving && clouds.coverage > 0) &&
                               frame.gain >= 1.f/16 && frame.gain <= 16;
            frame.solarTravel = compatible && !vp.reference ? vp.previousIllumination.solarTravel(view.lighting.daylight) : 0.f;
            frame.sceneMotion = moving;
            frame.overlayRegion = compatible && temporal && moving && !world->overlayMotion().empty() ?
                visibility::overlayRegion(frame.camera,vp.previousCamera,world->overlayMotion(),1.f/raster) : 0;
            frame.stationary = fixed && !moving ? std::min(vp.frames[1-slot].stationary+1, 128u) : 0;
            if (decalHistory) vk::DecalHistory::prepare(frame.decals,draws,*world,ages,frame.stationary != 0);
            const auto cameraDebug = (debug == DebugView::InScattering || debug == DebugView::Transmittance) ?
                                     DebugView::Lit : debug;
            frame.deferred.update(device, *world, draws, drawStreams, {
                .extent = vp.rasterSize, .current = frame.camera,
                .previous = vp.reference ? frame.sweep.previous : vp.previousCamera,
                .history = history, .debug = cameraDebug,
                .iteration = shared ? batch->iteration : cache.iteration(),
                .points = uint32_t(view.lighting.points.size()), .phase = frame.phase, .gain = frame.gain,
                .previousEye = vp.reference ? frame.sweep.eye : vp.previousPose.eye, .quality = quality,
                .temporal = bool(temporal), .adaptiveSampling = adaptiveSampling, .adaptiveCuts = adaptiveCuts,
                .stationary = fixed && !vp.reference, .moving = moving, .cameraMoved = cameraMoved,
                .solarTravel = frame.solarTravel, .shutter = frame.sweep.fraction, .renderScale = vp.scale(),
                .pose = poses.parameters(frame.pose,batch && batch->moved), .textureAges = frame.textureAges,
                .cameraPrimitives = vp.reference && !cameraPrimitives.empty() ? &cameraPrimitives : nullptr
            });
            if (effects.fog && !vp.reference)
                effects.fog.bind(device, frame.cameraPasses.fogSet, sampler, frame.targets, vp.frames[1-slot].targets.volume,
                         frame.deferred, vertices.handle, indices.handle);
            stamp(host.surfaces);
            // An unchanged world shares the first submitted ray scene.
            // Reserving its second copy now would build a second scratch
            // arena and retain an unused top-level structure as a spare.
            if (trace && (!reserveSlot || slot == vp.nextFrame))
                tracing.prepare(device, frame.rays, *world, draws);
            if (vp.reference) vp.path.prepare(pathTracer.settings,*world,view,frame.camera,history,frame.sweep.previous,frame.sweep.fraction);
        }
        stamp(host.rays);
        if (compiled.indirect())
            frame.indirect.prepare(device, culling, *world, draws, frame.sceneData.instances.handle, frame.camera);
        else
            frame.indirect.invalidate(); // A direct frame may have replaced the instance buffer.
    }
    stamp(host.indirect);
    if (reserveSlot) {
        rayMeshes.retain();
        return true;
    }
    uint32_t index{};
    BackBuffer output;
    if (vp.offscreen) {
        output.image = frame.targets.texture.handle;
        output.view = frame.targets.texture.view;
    } else {
        const auto acquired = vkAcquireNextImageKHR(gpu, swapchain, UINT64_MAX, frame.acquired, VK_NULL_HANDLE, &index);
        device.faults.observe(acquired,"Acquire swapchain image");
        if (!presentation.accept(acquired,"Acquire swapchain image")) return false;
        output = outputs[index];
    }

    // A fatal exception after acquisition may leave a signaled binary
    // semaphore or an unsignaled fence. Never wait on that slot again.
    if (!vp.offscreen) stamp(host.acquire);
    pendingPresent = true;
    check(vkResetCommandPool(gpu, frame.pool, 0), "Reset frame pool");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(frame.cmd, &begin), "Begin frame");
    record(vp, frame, output, view, draws, world, compiled, upload, timed, historyOnly);
    check(vkEndCommandBuffer(frame.cmd), "End frame");
    stamp(host.record);

    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = frame.cmd;
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = frame.acquired;
    wait.stageMask = vk::scope(rg::Access::Acquired).stage;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = output.rendered;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.waitSemaphoreInfoCount = submit.signalSemaphoreInfoCount = vp.offscreen ? 0u : 1u;
    submit.pWaitSemaphoreInfos = &wait;
    submit.pCommandBufferInfos = &command;
    submit.pSignalSemaphoreInfos = &signal;
    // Keep the fence signaled if acquisition returned early during resize.
    check(vkResetFences(gpu, 1, &frame.completed), "Reset frame fence");
    device.faults.check(vkQueueSubmit2(device.queue, 1, &submit, frame.completed), "Submit graphics");
    rayMeshes.retain();
    serial = frame.submission = pending.submissionId;
    if (cache && !vp.reference && world) cache.readBy(serial);
    stamp(host.submit);
    device.faults.submitted();
    frame.outputReady = vp.offscreen && !historyOnly;
    vp.historyReady = true;
    observation.ids.submission = serial;
    if (failure::enabled()) failure::record(failure::Phase::Submitted,trace::Kind::Count,observation.ids);
    if (timed) frame.profiler.submitted(compiled.plan(),observation);
    // Capture the first submission even if a Studio session starts midway
    // through play, then sample at most once per 120 submissions per binding.
    if (observation.session && (sampledSession != observation.session || sampledMode != observation.control ||
                        serial - sampledSerial >= 120)) {
        vk::PassProfiler::sampleMemory(device,observation,frameLeases());
        sampledSession = observation.session;
        sampledMode = observation.control;
        sampledSerial = serial;
    }
    if (compiled.inspect()) frame.indirect.submitted();
    if (feedback && !vp.reference) frame.feedback.submitted(*world,view);
    if (materials.sky()) materials.sky().submitted();
    if (world) {
        vp.phase = frame.phase+1;
        vp.previousExposure = view.lighting.compensation - view.lighting.ev100;
        vp.previousPose = view.camera();
        vp.previousViewport = view.viewport;
        vp.previousCamera = frame.camera;
        vp.previousProjection = projection;
        vp.previousScene = world->id();
        vp.previousTextures = textureVersion;
        vp.textureHistory.submitted();
        vp.previousWorldRevision = world->worldRevision();
        vp.previousIllumination.assign(view.lighting);
        vp.previousFog = view.fog;
        if (vp.reference) {
            vp.path.submitted(pathTracer.settings,*world, view);
            pending.pathSamples = vp.path.samples;
        } else {
            if (shared) {
                pending.sharedTransport = true;
                pending.surfaceTexels = batch->transport.surfaceTexels;
                pending.surfaceDemand = batch->transport.surfaceDemand;
                pending.surfaceCapacity = batch->transport.surfaceCapacity;
                pending.surfaceIteration = batch->transport.surfaceIteration;
            } else if (cache) {
                cache.submitted(*world, frame.surfaces, pending);
                if (batch) {
                    batch->transported = true;
                    batch->transport = pending;
                }
            }
            shadowProjection = shadow;
            shadowDirection = daylight.direction;
            shadowRegion=focus;
            voxelRegion=volume;
            shadowScene = world->id();
            shadowRevision = world->shadowRevision();
            voxelTopology = world->topologyRevision();
        }
        pending.shadowRendered = sun == Sun::Build || sun == Sun::Refresh;
        pending.voxelLightingUpdated = voxels && (pending.shadowRendered || sun == Sun::Relight);
        pending.voxelLightingPropagated = pending.voxelLightingUpdated && frame.voxelPlan.propagate;
        if (pending.voxelLightingUpdated) voxels.submitted(frame.voxelPlan,view.lighting);
        if (trace) tracing.submitted(frame.rays, *world, pending);
        poses.submitted(frame.pose,*world,pending);
        if (batch) {
            batch->moved |= frame.pose.changed;
            batch->volumeReady |= voxels && !vp.reference;
            batch->submitted = true;
        } else world->submitted();
        if (profile && pending.surfaceTexels) {
            std::cout << "Cache update: " << pending.surfaceTexels << " texels, iteration " << pending.surfaceIteration;
            if (pending.capturedSurfaces)
                std::cout << (pending.solarVisibilityOnly ? " sun visibility " :
                              pending.reusedOccluders ? " linked capture " :
                              pending.receiverLightCulling ? " receiver capture " :
                              pending.partialCapture ? " local capture " : " full capture ") << pending.capturedTexels;
            if (pending.relitLights)
                std::cout << " | relit sources " << pending.relitLights;
            if (pending.reusedLightCount)
                std::cout << " | retained lamps " << pending.reusedLightCount;
            if (pending.lampRays)
                std::cout << " | moving lamps " << pending.movingReceivers << " x "
                          << (pending.adaptiveLamps && pending.lampRays > 4 ? "4.." : "") << pending.lampRays
                          << (pending.adaptiveLamps ? " (weak down to 1/4 rate)" : "");
            if (pending.fixedBouncePeriod > 1)
                std::cout << " | fixed bounces 1/" << pending.fixedBouncePeriod;
            if (pending.settledLighting)
                std::cout << " | settled lamps " << pending.movingReceivers;
            std::cout << " | resident " << pending.surfaceTexels << '/' << pending.surfaceDemand
                      << " capacity " << pending.surfaceCapacity;
            std::cout << '\n';
        }
        if (profile && poses)
            std::cout << "Pose upload: " << pending.poseVertices << " vertices | BLAS refits " << pending.geometryRefits
                      << " | GPU skin " << pending.skinnedVertices << " | pose bytes " << pending.poseUploadBytes << '\n';
        if (profile)
            std::cout << "Scene uploads: " << pending.instanceUploads << " instances, "
                      << pending.materialUploads << " materials | shadow "
                      << (sun == Sun::Traced || vp.reference ? "traced" : pending.shadowRendered ? "rendered" : "cached")
                      << " | BLAS builds " << pending.geometryBuilds << " | TLAS builds " << pending.raySceneBuilt << '\n';
    }
    if (upload) stream->submitted(upload);
    vp.stats = pending;
    bool delivered = true;
    stamp(host.commit);
    if (!vp.offscreen) {
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = present.swapchainCount = 1;
        present.pWaitSemaphores = &output.rendered;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        const auto result = presentClock.present(device,present,view.skipPresentTiming ? 0 : serial,vp.stats.presentationTimed);
        stamp(host.present);
        device.faults.observe(result,"Present frame");
        delivered = presentation.accept(result,"Present frame");
    }
    pendingPresent = false;
    // A failed present is retried by the application. Publish a pick only
    // for the presentation that succeeds, even when acquisition had worked.
    if (view.pick && delivered && !batch)
        frame.pick.pending = graphics.picks.submit(frame.pick.metadata);
    vp.nextFrame = (vp.nextFrame + 1) % vp.frames.size();
    if (type!=Capture::None && delivered) {
        device.faults.check(vkWaitForFences(gpu, 1, &frame.completed, VK_TRUE, UINT64_MAX), "Wait for capture");
        // The capture fence also covers earlier submissions to this queue.
        resolveResults();
        if (timed && view.canvas && view.canvas->transfer)
            view.canvas->transfer->previousGpuMs=frame.profiler.previousCanvasMs();
        if (capture) save(vp,capture,type,view,frame);
        else {
            if (outputExposure) {
                // Capture::Display already includes host access to this
                // frame's exposure. No second submission or fence wait.
                const float ev=view.lighting.ev100;
                *outputExposure={ev,ev,view.lighting.compensation,false};
                if (effects.metering) {
                    const auto meter=frame.cameraPasses.meter.read(device);
                    *outputExposure={meter.x,meter.y,view.lighting.compensation,!view.meter.manual};
                }
            }
            const auto beginCopy = timed ? Clock::now() : Clock::time_point{};
            check(vmaInvalidateAllocation(device.allocator,pixels.allocation,0,VK_WHOLE_SIZE),"Read display pixels");
            const auto* src = static_cast<const uint32_t*>(pixels.mapped);
            const size_t count = size_t(vp.extent.width)*vp.extent.height;
            if (format==VK_FORMAT_B8G8R8A8_SRGB || format==VK_FORMAT_B8G8R8A8_UNORM) {
                if (mapped) *mapped = {src,count};
                else std::copy_n(src,outputPixels.size(),outputPixels.data());
            } else {
                if (mapped) {
                    convertedDisplay.resize(count);
                    outputPixels = convertedDisplay;
                }
                std::transform(src,src+outputPixels.size(),outputPixels.data(),[](uint32_t value) {
                    return (value&0xff00ff00u) | ((value&0x00ff0000u)>>16) | ((value&0xffu)<<16);
                });
                if (mapped) *mapped = outputPixels;
            }
            if (timed) host.displayCopy = std::chrono::duration<double,std::milli>(Clock::now()-beginCopy).count();
        }
        stamp(host.capture);
    }
    vp.stats.host = host;
    return delivered;
}

Renderer::Renderer(SDL_Window& window, Geometry geometry, ShaderPair shaders, RendererOptions options)
    : graphics(std::make_unique<Graphics>()), impl(std::make_unique<Impl>(*graphics)) {
    graphics->requested = options;
    impl->init(&window,{},std::move(geometry),shaders,std::move(options));
}

Renderer::Renderer(OffscreenTarget output, Geometry geometry, ShaderPair shaders, RendererOptions options)
    : graphics(std::make_unique<Graphics>()), impl(std::make_unique<Impl>(*graphics)) {
    graphics->requested = options;
    impl->init(nullptr,{output.width,output.height},std::move(geometry),shaders,std::move(options));
}

RendererRestartPlan::RendererRestartPlan(const Renderer& current)
    : options(current.graphics->requested), library(current.impl->library), program(current.graphics->program) {
    const auto& state = *current.impl;
    primaryReference = state.primary.requestedReference;
    options.pathTrace |= primaryReference || state.secondaryReferenceRequested();
    primaryScale = state.primary.requestedScale;
    if (state.primary.offscreen) output = {state.primary.requested.width,state.primary.requested.height};
    if (state.customDisplay) {
        displayName = state.post->name;
        displayCode = state.post->shader;
    }
    for (const auto& vp : state.viewports)
        if (vp->handle)
            cameras.push_back({vp->handle,vp->requested.width,vp->requested.height,vp->requestedScale,vp->requestedReference});
}

Renderer::~Renderer() = default;
void Renderer::Impl::invalidatePreparedTargets() {
    if (!preparing || !preparing->initialized) return;
    preparing->primary.requested = primary.requested;
    if (preparing->stagedTargets) {
        // These attachments have never been submitted. An in-flight
        // texture or geometry transfer has no dependency on them.
        preparing->releaseTargets(preparing->primary);
        preparing->stagedTargets = false;
    }
}

void Renderer::Impl::prepareTargets(const Impl& current) {
    const bool presentable=!current.presentation.invalid && current.swapchain && current.format==format;
    if (presentable || (current.primary.offscreen && current.primary.targetPlan)) {
        primary.extent=primary.offscreen ? primary.requested : current.primary.extent;
        primary.rasterSize=vk::TemporalAA::rasterSize(primary.extent,primary.scale());
        using Sun=vk::FrameGraph::Sun;
        const auto sun=!materials.set || primary.reference ? Sun::Absent :
                       materials.shadowImage() ? Sun::Build : Sun::Traced;
        allocateTargets(primary,graph(primary,Capture::None,sun,vk::FrameGraph::Visibility::Direct));
        stagedTargets=true;
    }
}

void Renderer::discardGeometry() noexcept {
    impl->preparing.reset();
}

GeometryProgress Renderer::prepareGeometry(Geometry geometry, ShaderPair shaders, bool analysed, uint64_t budget) {
    auto& active=*impl;
    active.collectRetirement();
    auto& pending=active.preparing;
    auto& device=graphics->device;
    device.faults.requireActive();
    const auto origin=active.preparationOrigin();
    if (pending && (pending->library!=geometry.library || pending->origin!=origin)) pending.reset();
    // Array uploads are independent of later mesh, environment, frame
    // graph and traversal setup. A complete row is the smallest transfer.
    const auto side=std::max({geometry.baseColor.size,geometry.surface.size,geometry.lighting.size});
    if (!geometry.library || !geometry.baseColor.size || !geometry.surface.size || active.pendingPresent ||
        side>device.limits.maxImageDimension2D || uint64_t(side)*4>budget ||
        (!active.primary.offscreen && (active.presentation.invalid || !active.swapchain)) ||
        !active.primary.targetPlan) {
        pending.reset();
        return {};
    }
    if (!pending) {
        if (device.allocationLimit) {
            uint64_t used{};
            vk::visitHeapStats(device,[&](const HeapMemory& heap) { used+=heap.allocated; });
            // Leave room for the active world's own working allocations.
            if (used>device.allocationLimit/2 || budget>device.allocationLimit-2*used) return {};
        }
        pending=std::make_unique<Impl>(*graphics);
        pending->speculative=true;
        pending->origin=origin;
        pending->library=geometry.library;
        pending->gpu=active.gpu;
    }
    auto& next=*pending;
    struct Restore {
        vk::Device& device;
        vk::RenderProfile profile;
        uint64_t limit;
        ~Restore() {
            static_cast<vk::RenderProfile&>(device)=profile;
            device.allocationLimit=limit;
        }
    } restore{device,device,device.allocationLimit};
    if (device.allocationLimit) device.allocationLimit-=std::min<uint64_t>(device.allocationLimit/8,64ull<<20);
    try {
        if (!next.initialized && !next.materials.layersReady()) {
            const auto sent=next.materials.prepareLayers(geometry,budget);
            if (sent) return {GeometryStage::Textures,sent};
            if (!next.materials.layersReady()) return {GeometryStage::Waiting,0};
        }
        if (!analysed) return {GeometryStage::Waiting,0};
        if (!next.initialized) {
            auto options=graphics->requested;
            options.pathTrace=active.primary.requestedReference;
            options.renderScale=active.primary.requestedScale;
            static_cast<vk::RenderProfile&>(device)=graphics->startup;
            next.libraryUpload=std::make_unique<vk::GeometryUpload>(device);
            if (!next.init(active.window,active.primary.requested,geometry,shaders,std::move(options),
                           active.format,next.libraryUpload.get()))
                return {GeometryStage::Direct,0};
            next.preparedProfile=device;
            next.initialized=true;
        }
        if (!next.libraryUpload->empty())
            return next.libraryUpload->step(geometry,budget);
        if (!next.stagedTargets) {
            static_cast<vk::RenderProfile&>(device)=next.preparedProfile;
            next.primary.targetRevision=active.primary.targetRevision;
            next.prepareTargets(active);
        }
        return {GeometryStage::Ready,0};
    } catch (...) {
        pending.reset();
        throw;
    }
}

void Renderer::replaceGeometry(Geometry geometry, ShaderPair shaders) {
    installGeometry(std::move(geometry),shaders,false);
}

void Renderer::replaceGeometry(Geometry geometry, ShaderPair shaders, uint64_t allocationLimit) {
    const auto previous=graphics->requested.allocationLimit;
    setAllocationLimit(allocationLimit);
    try {
        replaceGeometry(std::move(geometry),shaders);
    } catch (...) {
        setAllocationLimit(previous);
        throw;
    }
}

void Renderer::installGeometry(Geometry geometry, ShaderPair shaders, bool prepared) {
    if (impl->pendingPresent)
        throw std::runtime_error("Cannot replace geometry after a presentation failure. Recreate the renderer.");
    impl->device.faults.requireActive();
    auto options = graphics->requested;
    options.pathTrace = impl->primary.requestedReference;
    options.renderScale = impl->primary.requestedScale;
    auto next=std::move(impl->preparing);
    if (!prepared || (next && (next->library!=geometry.library || next->origin!=impl->preparationOrigin())))
        next.reset();
    if (!next) {
        next=std::make_unique<Impl>(*graphics);
        next->origin=impl->preparationOrigin();
    }
    // An initialized binding already owns the complete library. Wait on
    // its transfer fences below even if a resize requires fresh targets.
    // Other exchanges retain the synchronous drain and rollback path.
    const bool ready=next->initialized;
    if (!ready) waitIdle();
    vk::RenderProfile& profile = graphics->device;
    const auto previous = profile;
    profile=next->initialized ? next->preparedProfile : graphics->startup;
    try {
        if (!next->initialized)
            next->init(impl->window,impl->primary.requested,std::move(geometry),shaders,std::move(options),impl->format);
        else {
            trace::Span preparedBinding(trace::Kind::RenderStage,next->stagedTargets ? 2 : 1,"preparedBinding");
            // A crossing may arrive between any two chunks. Complete only
            // the unsent ranges. No later draw of the old world is drained
            // when all outstanding data is already in flight.
            next->libraryUpload->complete(geometry);
            next->finishUploads();
        }
        if (impl->customDisplay) {
            next->setDisplayPass({impl->post->name,impl->post->shader},next->format);
            next->customDisplay = true;
        }
        // Keep presentation alive while staging both new frame slots. A
        // pending resize follows the normal surface-recovery path instead.
        // Preserve live camera identities. Their old library's image
        // contents and histories expire on a successful exchange.
        for (size_t i = 0; i < impl->viewports.size(); ++i) {
            const auto& src = *impl->viewports[i];
            if (!src.handle) continue;
            while (next->viewports.size()<=i) next->reserveViewport();
            auto& dst=*next->viewports[i];
            next->requestReference(dst,src.requestedReference);
            dst.handle = src.handle;
            dst.requested = src.requested;
            dst.requestScale(src.requestedScale,bool(next->temporal),graphics->requested.antialiasing);
            dst.targetRevision = src.targetRevision;
        }
        next->surfaceRevision = impl->surfaceRevision;
        // A live draw may have advanced the counter since prefetch.
        // Count the staged allocation or the one about to be made, once.
        next->primary.targetRevision = impl->primary.targetRevision+uint64_t(next->stagedTargets);
        next->surfaceReconnects = impl->surfaceReconnects;
        next->presentation = impl->presentation;
        const bool presentable = !impl->presentation.invalid && impl->swapchain && impl->format == next->format;
        if (!next->stagedTargets) next->prepareTargets(*impl);
        if (ready && !impl->markRetirement()) waitIdle();
        if (presentable) {
            next->activeMode = impl->activeMode;
            next->canCapture = impl->canCapture;
            // Last step after all potentially throwing allocation work.
            next->swapchain = std::exchange(impl->swapchain,VK_NULL_HANDLE);
            next->presentClock = std::exchange(impl->presentClock,{});
            next->outputs.swap(impl->outputs);
        }
    } catch (...) {
        next.reset();
        profile = previous;
        throw;
    }
    next->speculative=false;
    next->onTimings.swap(impl->onTimings);
    next->serial = impl->serial;
    next->primary.stats.submissionId = impl->primary.stats.submissionId;
    next->geometryRevision = impl->geometryRevision+1;
    if (const auto key=trace::ticket()) {
        // Both bindings still exist here. This measures the allocation
        // overlap at publication, excluding any earlier temporary peaks.
        uint64_t overlap{};
        vk::visitHeapStats(graphics->device,[&](const HeapMemory& heap) { overlap+=heap.allocated; });
        trace::current().recorder->resolve(key,trace::Kind::Allocation,overlap,"geometryOverlap");
    }
    impl.swap(next);
    if (next->retirement) impl->retiring=std::move(next);
}

bool Renderer::usesGeometry(const GeometryKey& library) const noexcept {
    return library && impl->library == library;
}

void Renderer::replaceTextureLayers(const GeometryKey& library, std::span<const TexturePatch> patches) {
    impl->device.faults.requireActive();
    if (!usesGeometry(library))
        throw std::invalid_argument("Texture change targets another geometry library");
    if (impl->pendingPresent)
        throw std::runtime_error("Cannot update textures after a presentation failure. Recreate the renderer.");
    impl->materials.replace(patches);
    impl->cache.refreshMaterials(patches);
    ++impl->geometryRevision;
    impl->shadowScene = 0;
    impl->cache.invalidateCapture();
}

ViewportState& Renderer::Impl::lookup(ViewportHandle id) const {
    if (id) {
        for (const auto& vp : viewports)
            if (vp->handle == id) return *vp;
    }
    throw std::invalid_argument("Invalid or expired renderer viewport");
}

VkExtent2D Renderer::Impl::checkedExtent(uint32_t width, uint32_t height) const {
    const auto& limits = device.limits;
    if (!width || !height || width > limits.maxImageDimension2D || height > limits.maxImageDimension2D ||
        width > limits.maxFramebufferWidth || height > limits.maxFramebufferHeight ||
        width > limits.maxViewportDimensions[0] || height > limits.maxViewportDimensions[1])
        throw std::invalid_argument("Invalid viewport dimensions");
    return {width,height};
}

ViewportHandle Renderer::createViewport(uint32_t width, uint32_t height) {
    const auto size = impl->checkedExtent(width,height);
    const auto freeSlot=std::ranges::find_if(impl->viewports,[](const auto& slot) { return !slot->handle; });
    auto& vp = freeSlot!=impl->viewports.end() ? **freeSlot : impl->reserveViewport();
    vp.handle = {nextViewport.fetch_add(1,std::memory_order_relaxed)};
    vp.requested = size;
    vp.requestScale(graphics->requested.renderScale,bool(impl->temporal),graphics->requested.antialiasing);
    return vp.handle;
}

void Renderer::resizeViewport(ViewportHandle viewport, uint32_t width, uint32_t height) {
    impl->lookup(viewport).requested = impl->checkedExtent(width,height);
}

void Renderer::destroyViewport(ViewportHandle viewport) {
    auto& vp = impl->lookup(viewport);
    waitIdle();
    impl->releaseView(vp);
    vp.handle = {};
    vp.requested = vp.extent = vp.rasterSize = {};
    vp.previousScene = vp.targetRevision = vp.nextFrame = 0;
    vp.reference = vp.requestedReference = false;
    vp.previousIllumination = {};
    vp.path = {};
    vp.stats = {};
}

ViewportInfo Renderer::viewportInfo(ViewportHandle viewport) const {
    const auto& vp = impl->lookup(viewport);
    const bool ready = impl->published(vp);
    return {vp.requested.width,vp.requested.height,vp.targetPlan ? vp.rasterSize.width : 0,
            vp.targetPlan ? vp.rasterSize.height : 0,vp.targetRevision,ready,vp.reference,vp.renderScale};
}

SceneStats Renderer::sceneStats(ViewportHandle viewport) const {
    return impl->lookup(viewport).stats;
}

void Renderer::setRenderScale(float scale) {
    impl->primary.requestScale(scale,bool(impl->temporal),graphics->requested.antialiasing);
}

bool Renderer::trySetQuality(RayQuality quality) {
    if (quality != RayQuality::Balanced && quality != RayQuality::High && quality != RayQuality::Ultra)
        throw std::invalid_argument("Invalid ray sample budget");
    if (quality == impl->quality) return true;
    auto& options = graphics->requested;
    // These passes specialize their storage or pipeline at construction.
    // Don't invalidate a pending library exchange or any in-flight plans.
    if (impl->preparing || (impl->cache && !options.localSurfaceUpdates)) return false;
    if (impl->effects.fog || impl->effects.motion || impl->effects.defocus) {
        if (!options.liveEffects) return false;
        configureEffects(options.effects(),quality);
    }
    options.quality = impl->quality = quality;
    impl->adaptiveSampling = impl->filter && quality != RayQuality::Ultra && options.adaptiveSampling;
    impl->adaptiveCuts = impl->filter && quality != RayQuality::Ultra && options.adaptiveCuts;
    if (impl->cache) impl->cache.setQuality(quality);
    impl->primary.previousScene = 0;
    for (auto& vp : impl->viewports) vp->previousScene = 0;
    return true;
}

void Renderer::setEnvironment(const Environment* source) {
    auto& r=*impl;
    r.device.faults.requireActive();
    if (!r.sceneDataLayout) throw std::invalid_argument("Environment lighting requires a material scene");
    if (r.pendingPresent)
        throw std::runtime_error("Cannot switch lighting after a presentation failure. Recreate the renderer.");
    std::optional<Environment> fallback;
    const auto& env=source ? *source : fallback.emplace(Environment::uniform());
    env.validate();
    waitIdle();
    auto next=r.materials.prepareLighting(env);
    // The next level may use the traced integrator, even when this level
    // uses raster lighting. Prepare its sampler before making the sky live.
    vk::RayScene::uploadSky(r.device,env,next->distribution);
    const auto update=[&](ViewportState& vp) {
        for (auto& frame : vp.frames) {
            if (frame.rays.set) r.tracing.bindSky(r.device,frame.rays,next->distribution.handle);
            if (frame.sceneData.set && !frame.targets.backdrop.view)
                frame.sceneData.bindBackdrop(r.device,next->brdf.view);
        }
        vp.previousScene=0;
        vp.path={};
    };
    update(r.primary);
    for (auto& vp : r.viewports) update(*vp);
    r.materials.installLighting(next);
    if (source) graphics->panorama=next;
    else {
        graphics->panorama.reset();
        graphics->uniform=next;
    }
    r.preparing.reset();
    r.cache.restart();
}

void Renderer::setFrameProgram(const FrameProgram* source) {
    auto& r=*impl;
    r.device.faults.requireActive();
    if (!source && !graphics->program) return;
    if (!r.sceneDataLayout) throw std::invalid_argument("A frame pass requires a material scene");
    if (r.pendingPresent)
        throw std::runtime_error("Cannot switch frame passes after a presentation failure. Recreate the renderer.");
    std::shared_ptr<const FrameProgram> program;
    std::unique_ptr<vk::FrameEffect> next;
    if (source) {
        program=std::make_shared<FrameProgram>(source->instructions());
        next=std::make_unique<vk::FrameEffect>(r.device);
        vk::PipelineBatch batch(r.device);
        const auto count=uint32_t(r.primary.frames.size()*(1+graphics->requested.viewportCapacity));
        next->init(batch,*program,count);
        batch.finish(1,false);
    }
    waitIdle();
    const auto reset=[&](ViewportState& vp) {
        r.releaseTargets(vp);
        vp.previousScene=0;
        vp.path={};
    };
    reset(r.primary);
    for (auto& vp : r.viewports) reset(*vp);
    for (auto& graph : r.graphs) graph.reset();
    r.preparing.reset();
    r.effect=std::move(next);
    graphics->program=std::move(program);
}

bool Renderer::setEffects(RenderEffects next) {
    if (graphics->requested.effects()==next) return false;
    configureEffects(next,impl->quality);
    return true;
}

void Renderer::configureEffects(RenderEffects next, RayQuality quality) {
    const auto previous=graphics->requested.effects();
    if (!graphics->requested.liveEffects || !impl->sceneDataLayout || impl->debug!=DebugView::Lit || impl->colorChart)
        throw std::invalid_argument("Live effects require a lit material scene with liveEffects enabled");
    if (next.clouds && !next.atmosphere)
        throw std::invalid_argument("Clouds require atmospheric lighting");
    if (impl->pendingPresent)
        throw std::runtime_error("Cannot switch effects after a presentation failure. Recreate the renderer.");
    waitIdle();
    auto& device=impl->device;
    // Allocate independently of the active descriptors. Until the last
    // potentially failing allocation succeeds, the previous passes, camera
    // output and geometry remain drawable.
    vk::PipelineBatch batch(device);
    std::unique_ptr<vk::Sky> sky;
    if (previous.atmosphere!=next.atmosphere || previous.clouds!=next.clouds)
        sky=impl->materials.prepareSky(batch,next.atmosphere,next.clouds);
    struct Staged {
        vk::Device& device;
        vk::CameraPasses passes;
        std::vector<vk::CameraBindings> frames;
        ~Staged() {
            for (auto& frame : frames) frame.destroy(device);
            passes.destroy(device);
        }
    } stage{device,{},{}};
    const bool cameras=quality!=impl->quality || previous.volumetrics!=next.volumetrics ||
        previous.metering!=next.metering || previous.localExposure!=next.localExposure ||
        previous.depthOfField!=next.depthOfField || previous.motionBlur!=next.motionBlur;
    const auto count=uint32_t(impl->primary.frames.size()*(1+graphics->requested.viewportCapacity));
    const auto& options=graphics->requested;
    if (cameras) {
        auto setup=options;
        setup.setEffects(next);
        setup.quality=quality;
        stage.passes.init(device,batch,setup,true,count);
        const VkDescriptorSetLayout sets[]={impl->materials.layout,impl->sceneDataLayout,
                                           impl->deferredLayout,impl->tracing.layout};
        const auto layouts=impl->trace ? 4u : impl->deferredLayout ? 3u : 2u;
        stage.passes.initFog(device,batch,setup,count,{sets,layouts},bool(impl->cache),
                             impl->software && impl->trace,bool(impl->voxels));
        if (impl->cache) impl->cache.prepareMedium(batch,stage.passes.fog.tile);
    }
    batch.finish(options.pipelineWorkers,options.profile || bool(impl->onTimings));
    if (cameras) {
        stage.frames.resize(impl->primary.frames.size()*(1+impl->viewports.size()));
        for (auto& frame : stage.frames) stage.passes.allocate(device,frame);
        if (impl->cache) impl->cache.setMedium(device,stage.passes.fog.tile);
    }

    // No target can keep a graph pointer across this exchange. Images are
    // rebuilt lazily at the next requested resolution, as on a resize.
    static_assert(std::is_nothrow_swappable_v<vk::CameraPasses> && std::is_nothrow_swappable_v<vk::CameraBindings>);
    size_t i=0;
    const auto reset=[&](ViewportState& vp) {
        impl->releaseTargets(vp);
        vp.previousScene=0;
        if (cameras) for (auto& frame : vp.frames)
            std::swap(frame.cameraPasses,stage.frames[i++]);
    };
    reset(impl->primary);
    for (auto& vp : impl->viewports) reset(*vp);
    for (auto& graph : impl->graphs) graph.reset();
    if (cameras) std::swap(impl->effects,stage.passes);
    if (sky) impl->materials.installSky(std::move(sky));
    impl->cache.restart();
    impl->shadowScene=0;
    // A speculative level upload has the old attachment plan. Its eventual
    // publication will prepare against the newly selected effects instead.
    impl->preparing.reset();
    graphics->requested.setEffects(next);
}

void Renderer::setRenderScale(ViewportHandle viewport, float scale) {
    impl->lookup(viewport).requestScale(scale,bool(impl->temporal),graphics->requested.antialiasing);
}

void Renderer::setPathTracing(ViewportHandle viewport, bool enabled) {
    impl->requestReference(impl->lookup(viewport),enabled);
}

bool Renderer::renderViewport(ViewportHandle viewport, const View& view, RenderScene& scene, const char* capture) {
    return impl->render(impl->lookup(viewport),view,scene.draws(),&scene,{.capture=capture});
}

void Renderer::resize() {
    if (!impl->window) throw std::logic_error("Specify an OffscreenTarget size for headless rendering");
    impl->presentation.resizePending = true;
}

void Renderer::recreateSurface() {
    if (!impl->window) throw std::logic_error("An offscreen renderer has no window surface");
    impl->presentation.rebuildSurface();
}

void Renderer::resize(OffscreenTarget output) {
    if (impl->window) throw std::logic_error("A window supplies its own size");
    const auto extent = impl->checkedExtent(output.width,output.height);
    auto& r = *impl;
    if (r.primary.requested.width == extent.width && r.primary.requested.height == extent.height) return;
    r.primary.requested = extent;
    r.invalidatePreparedTargets();
    // Reservations are valid for one more draw at the same size only.
    // The mapped read waited for its producing fence. Studio drains the
    // old CPU reader before changing the dimensions of its display.
    r.canRetain = r.retentionFailed = false;
    if (r.pendingPresent || r.device.faults.lost()) return;
    r.device.destroy(r.sparePixels);
    r.spareCapacity = 0;
    // Keep the main slot during small resizes. A switch from a large
    // Play surface to a much smaller editor panel can give it back too.
    const auto count = VkDeviceSize(extent.width) * extent.height;
    if (r.pixelCapacity > 2 * count * sizeof(uint32_t)) {
        r.device.destroy(r.pixels);
        r.pixelCapacity = 0;
    }
    if (r.convertedDisplay.capacity() > 2 * count)
        std::vector<uint32_t>().swap(r.convertedDisplay);
}
void Renderer::setAllocationLimit(uint64_t bytes) {
    if (graphics->device.allocationLimit!=bytes) {
        discardGeometry();
        impl->collectRetirement();
    }
    graphics->requested.allocationLimit = bytes;
    graphics->device.allocationLimit = bytes;
}
void Renderer::waitIdle() {
    impl->device.faults.requireActive();
    impl->device.faults.check(vkDeviceWaitIdle(impl->gpu), "Wait for submitted frames");
    impl->resolveResults();
}
uint32_t Renderer::readPresentationTimings(std::span<PresentTiming> output) {
    impl->device.faults.requireActive();
    return impl->presentClock.read(impl->device,impl->swapchain,impl->surfaceRevision,output);
}
bool Renderer::usesSurfaceCache() const { return bool(impl->cache); }
SurfacePlan Renderer::surfacePlan() const noexcept { return impl->surfacePreparation; }
bool Renderer::canPathTrace() const { return impl->pathTracer.available(); }
void Renderer::setPathTracing(bool enabled) {
    impl->requestReference(impl->primary,enabled);
}
void Renderer::setTimingCallback(TimingCallback callback) {
    impl->device.faults.requireActive();
    if (callback && !impl->device.timestampBits)
        throw std::invalid_argument("GPU timestamps are unavailable on this queue");
    impl->onTimings = std::move(callback);
}
void Renderer::setDisplayPass(DisplayPass pass) {
    impl->device.faults.requireActive();
    vk::validateDisplayShader(pass.fragment);
    impl->setDisplayPass(pass, impl->format);
    impl->customDisplay = true;
}
void Renderer::resetDisplayPass() {
    impl->device.faults.requireActive();
    impl->resetDisplayPass(impl->format);
    impl->customDisplay = false;
}
bool Renderer::render(const View& view, std::span<const Draw> draws, const char* capture) {
    return impl->render(impl->primary,view, draws, nullptr, {.capture=capture});
}

PickResult Renderer::pickDisplay(const PickRequest& request, RenderScene& scene) {
    auto& r = *impl;
    auto& vp = r.primary;
    r.device.faults.requireActive();
    // Geometry and texture streams can be shared by several cameras.
    // Only the most recent submission may borrow them without a redraw.
    if (!vp.offscreen || !r.supportsPicking || r.pendingPresent || !r.published(vp) ||
        vp.stats.submissionId != r.serial || vp.previousScene != scene.id() ||
        vp.previousWorldRevision != scene.worldRevision() ||
        (r.materials.stream && vp.previousTextures != r.materials.stream->stats().revision))
        throw std::invalid_argument("Picking needs a current offscreen display and its unchanged scene");
    vk::PickStream::validatePosition(request);
    auto& frame = vp.frames[1-vp.nextFrame];
    r.device.faults.check(vkWaitForFences(r.gpu,1,&frame.completed,VK_TRUE,UINT64_MAX),"Wait for displayed geometry");
    r.cache.completeThrough(frame.submission);
    // Preserve any ordinary queued result before reusing its 1x1 targets.
    auto& pick = frame.pick;
    pick.resolve(r.device);
    View view{};
    view.setCamera(vp.previousPose);
    view.viewport=vp.previousViewport;
    view.pick = request;
    SceneStats stats{.submissionId=vp.stats.submissionId};
    const auto draws = scene.draws();
    r.picking.init(r.device,r.sceneLayout,draws);
    pick.prepare(r.device,vp.extent,view,scene,draws,r.geometryRevision,stats);

    using rg::Access;
    vk::Device::StaticTransfer transfer;
    const auto cmd = r.device.beginTransfer(transfer);
    vk::prepareSample(cmd,pick.ids.handle,0,Access::Undefined,Access::ColorWrite);
    vk::prepareSample(cmd,pick.depth.handle,0,Access::Undefined,Access::DepthWrite,VK_IMAGE_ASPECT_DEPTH_BIT);
    r.picking.record(cmd,pick,r.sceneLayout,r.materials.set,frame.sceneData.set,r.vertices.handle,r.indices.handle,draws);
    vk::prepareSample(cmd,pick.ids.handle,0,Access::ColorWrite,Access::CopySource);
    pick.copy(cmd);
    r.device.submitReadback(transfer,cmd);
    auto result = pick.metadata;
    pick.read(r.device,result);
    return result;
}

void Renderer::saveReferenceEXR(const char* filename) {
    impl->device.faults.requireActive();
    const auto& vp = impl->primary;
    if (!filename || !*filename || !vp.offscreen || !vp.reference || impl->pendingPresent ||
        !impl->published(vp) || !vp.stats.pathSamples || vp.stats.pathSamples != vp.path.samples)
        throw std::invalid_argument("A completed offscreen path-traced frame and EXR filename are required");
    const auto& frame = vp.frames[1-vp.nextFrame];
    impl->pathTracer.save(impl->device,frame.targets.hdr.handle,vp.extent,vp.path,filename);
}

void Renderer::accumulate(const View& view, RenderScene& scene) {
    auto& primary = impl->primary;
    if (!primary.offscreen || view.pick || view.canvas || !view.layers.empty())
        throw std::invalid_argument("Intermediate samples require an offscreen camera without picks or overlays");
    if (!impl->render(primary,view,scene.draws(),&scene,{.historyOnly=true}))
        throw std::runtime_error("Offscreen accumulation failed");
}

void Renderer::renderDisplay(const View& view, RenderScene& scene, std::span<uint32_t> output,
                             DisplayExposure* exposure) {
    auto& primary = impl->primary;
    if (!primary.offscreen || !output.data() ||
        output.size()!=size_t(primary.requested.width)*primary.requested.height)
        throw std::invalid_argument("Expected the complete offscreen display buffer");
    if (!impl->render(primary,view,scene.draws(),&scene,{.outputPixels=output,.outputExposure=exposure}))
        throw std::runtime_error("Offscreen display frame was not delivered");
    // A project opened from this Studio session can use the completed
    // pipelines while its parent window is still running.
    impl->device.pipelines.afterDisplay(impl->device.handle);
}

std::span<const uint32_t> Renderer::renderMappedDisplay(const View& view, RenderScene& scene,
                                                         DisplayExposure* exposure) {
    auto& primary = impl->primary;
    if (!primary.offscreen) throw std::invalid_argument("Expected an offscreen display");
    std::span<const uint32_t> mapped;
    if (!impl->render(primary,view,scene.draws(),&scene,{.outputExposure=exposure,.mapped=&mapped}) ||
        mapped.size()!=size_t(primary.requested.width)*primary.requested.height)
        throw std::runtime_error("Offscreen display frame was not delivered");
    impl->device.pipelines.afterDisplay(impl->device.handle);
    impl->canRetain = mapped.data()==impl->pixels.mapped;
    return mapped;
}

bool Renderer::retainMappedDisplay() {
    auto& r = *impl;
    if (!r.canRetain || r.retentionFailed) return false;
    r.canRetain = false;
    // The mapped read waited for the producing fence. Only the UI can
    // still be reading that buffer. Never write into it on the next draw.
    const auto bytes = VkDeviceSize(r.primary.extent.width)*r.primary.extent.height*4;
    if (r.spareCapacity < bytes) {
        // Leave application budgets available to scene assets. A missed
        // reservation only delays the next draw until the UI finishes.
        if (r.device.allocationLimit) return false;
        r.device.destroy(r.sparePixels);
        r.spareCapacity = 0;
        try {
            r.device.buffer(r.sparePixels,bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);
        } catch (const VulkanMemoryError&) {
            r.sparePixels = {};
            r.retentionFailed = true;
            return false;
        }
        r.spareCapacity = bytes;
    }
    std::swap(r.pixels,r.sparePixels);
    std::swap(r.pixelCapacity,r.spareCapacity);
    return true;
}

bool Renderer::reserveFrames(const View& view, RenderScene& scene, const char* capture) {
    if (impl->serial || impl->materials.stream || view.pick || view.exposure || view.canvas || !view.layers.empty())
        throw std::invalid_argument("Reserve a fixed scene before its first submission without overlays or picks");
    auto& vp = impl->primary;
    const auto draws = scene.draws();
    // Both in-flight slots need their own scene and lighting buffers.
    // Use the ordinary preparation path up to (but never including) acquire.
    for (size_t slot = 0; slot < vp.frames.size(); ++slot) {
        if (!impl->render(vp,view,draws,&scene,{.capture=capture,.reserveSlot=slot})) return false;
    }
    return true;
}

bool Renderer::render(const View& view, RenderScene& scene, const char* capture) {
    return impl->render(impl->primary,view, scene.draws(), &scene, {.capture=capture});
}

bool Renderer::renderViews(RenderScene& scene, std::span<const CameraRender> cameras, DisplayReadback display) {
    if (cameras.empty()) throw std::invalid_argument("No camera submissions");
    const bool readback = display.mapped || !display.pixels.empty() || display.exposure;
    if (readback) {
        const auto size = impl->primary.requested;
        if (!impl->primary.offscreen || cameras.back().target || cameras.back().capture ||
            (display.mapped ? !display.pixels.empty() :
             (!display.pixels.data() || display.pixels.size()!=size_t(size.width)*size.height)))
            throw std::invalid_argument("Expected a complete offscreen composite display buffer or mapping");
    }
    const auto draws = scene.draws();
    const auto& base = cameras.front().view;
    // One primary target plus a uint8_t count of additional viewports.
    // Staging a validated camera batch never allocates.
    static_assert(sizeof(RendererOptions::viewportCapacity)==1);
    std::array<ViewportState*,256> storage;
    std::span<ViewportState*> slots{storage.data(),size_t(0)};
    size_t picks = 0;
    for (const auto& request : cameras) {
        auto& vp = request.target ? impl->lookup(request.target) : impl->primary;
        if (!request.target && &request != &cameras.back())
            throw std::invalid_argument("The primary target must be the final camera");
        if (std::ranges::contains(slots,&vp)) throw std::invalid_argument("Duplicate camera target");
        const auto& view = request.view;
        if (view.resetTransport != base.resetTransport || view.fog != base.fog ||
            !sameLighting(view.lighting,base.lighting))
            throw std::invalid_argument("Cameras must share scene lighting, fog and transport reset");
        std::optional<View> withLights;
        impl->validate(vp,litView(view,&scene,withLights),draws,&scene,picks);
        if (view.exposure) {
            const bool history = !view.cut && vp.previousScene == scene.id() &&
                vp.previousViewport == view.viewport && vp.previousPose.projection == view.camera().projection &&
                vp.previousWorldRevision == scene.lastWorldRevision() && vp.targetPlan && vp.targetReference &&
                vp.previousTextures == (impl->materials.stream ? impl->materials.stream->stats().revision :
                                        impl->geometryRevision) &&
                (!vp.offscreen || (vp.requested.width == vp.extent.width && vp.requested.height == vp.extent.height));
            vp.path.validateExposure(impl->pathTracer.settings,*view.exposure,history);
        }
        if (view.pick) ++picks;
        for (const auto& layer : view.layers) {
            (void)layerRectangle(layer,vp.offscreen ? vp.requested : VkExtent2D{});
            const auto& source = impl->lookup(layer.source);
            if (&source == &vp || (!std::ranges::contains(slots,&source) && !viewportInfo(layer.source).ready))
                throw std::invalid_argument("Missing camera texture for viewport layer");
        }
        if (slots.size()==storage.size()) throw std::length_error("Too many camera targets");
        storage[slots.size()]=&vp;
        slots=std::span(storage).first(slots.size()+1);
    }
    // Resolve a pending resize before advancing *any* camera. A new
    // presentation format can invalidate previously published textures.
    if (impl->window && !cameras.back().target) {
        if (impl->presentation.pending()) {
            const auto priorFormat = impl->format;
            if (!impl->refreshSurface()) return false;
            if (priorFormat != impl->format)
                for (size_t i = 0; i < cameras.size(); ++i)
                    for (const auto& layer : cameras[i].view.layers)
                        if (!std::ranges::contains(std::span(slots).first(i),&impl->lookup(layer.source)))
                            throw std::invalid_argument("Viewport layer needs a rendered image after a format change");
        }
        const auto& game = cameras.back().view;
        if (game.exposure && game.exposure->index && !impl->primary.targetPlan) return false;
        (void)displayRectangle(game,impl->primary.extent);
        for (const auto& layer : game.layers) (void)layerRectangle(layer,impl->primary.extent);
    }
    CameraBatch batch{scene};
    if (auto* stream = impl->materials.stream.get(); stream &&
        std::ranges::none_of(cameras,[](const auto& c) { return c.view.exposure && c.view.exposure->index; })) {
        const bool wait = std::ranges::any_of(cameras,[](const auto& c) {
            return c.view.waitForTextures || c.view.exposure;
        });
        stream->resetPriorities(!wait);
        for (size_t i = 0; i < cameras.size(); ++i) {
            const auto size = slots[i]->offscreen ? slots[i]->requested : slots[i]->extent;
            // The previous fence pass has already collected per-camera
            // demand. Never wait for a sibling just to choose textures.
            stream->observe(scene,cameras[i].view,size.width,size.height,
                            slots[i]->reference || !slots[i]->matchesTargets() ? nullptr : &slots[i]->demand);
        }
        stream->select();
        if (wait) {
            impl->materials.preload();
        } else batch.uploadTarget = slots.back();
    }
    for (size_t i = 0; i < cameras.size(); ++i) {
        FrameDelivery delivery{.capture=cameras[i].capture};
        if (readback && i+1==cameras.size()) {
            delivery.outputPixels=display.pixels;
            delivery.outputExposure=display.exposure;
            delivery.mapped=display.mapped;
        }
        if (!impl->render(*slots[i],cameras[i].view,draws,&scene,delivery,&batch)) return false;
    }
    if (readback) {
        impl->device.pipelines.afterDisplay(impl->device.handle);
        impl->canRetain = display.mapped && display.mapped->data()==impl->pixels.mapped;
    }
    // A secondary camera can complete before the window rejects a frame.
    // Publish the group's picks together so a retry never duplicates one.
    for (size_t i = 0; i < cameras.size(); ++i) {
        if (!cameras[i].view.pick) continue;
        auto& vp = *slots[i];
        auto& pick = vp.frames[(vp.nextFrame+vp.frames.size()-1)%vp.frames.size()].pick;
        pick.pending = graphics->picks.submit(pick.metadata);
    }
    return true;
}

PresentMode Renderer::presentMode() const {
    if (!impl->window) throw std::logic_error("An offscreen renderer has no presentation mode");
    return impl->activeMode;
}

RendererInfo Renderer::info() const {
    RendererInfo result;
    const auto& device = impl->device;
    result.device = device.faults.adapter;
    result.driver = device.faults.driver;
    result.vendorId = device.faults.vendorId;
    result.deviceId = device.faults.deviceId;
    result.driverVersion = device.faults.driverVersion;
    result.faultReports = device.faults.reports();
    result.bcTextures = device.bcTextures;
    result.diagnosticCheckpoints = device.faults.checkpoints();
    result.checkpointCount = device.faults.markerCount();
    result.offscreen = impl->primary.offscreen;
    result.viewportCapacity = graphics->requested.viewportCapacity;
    for (const auto& vp : impl->viewports) result.activeViewports += uint32_t(bool(vp->handle));
    result.pickingAvailable = impl->supportsPicking;
    result.geometryRevision = impl->geometryRevision;
    result.surfaceRevision = impl->surfaceRevision;
    result.presentation = impl->presentClock.status;
    result.sunShadowMap = impl->materials.shadowImage() != VK_NULL_HANDLE;
    result.voxelLighting = bool(impl->voxels);
    result.surfaceReconnects = impl->surfaceReconnects;
    result.targetRevision = impl->primary.targetRevision;
    result.path = impl->path;
    result.rays = !impl->trace ? RayMode::Off : impl->software ? RayMode::Software : RayMode::Hardware;
    result.ambient = impl->ao.mode;
    result.rasterLightSamples = device.rasterLightSamples;
    result.submission = submissionMode(impl->culling.mode);
    if (impl->filter) result.gather = impl->filter.queue ? GatherMode::Grouped : GatherMode::Fragment;
    result.samples = uint32_t(device.samples);
    result.colorBits = device.cameraFormat == vk::referenceFormat ? 32 : 16;
    result.maxTextureSide = device.limits.maxImageDimension2D;
    result.maxTextureLayers = device.limits.maxImageArrayLayers;
    result.maxStorageBytes = device.maxStorageRange;
    result.maxLightSources = std::min<size_t>({LightBudget::capacity,impl->voxels.lightLimit(!impl->trace),
        (device.maxStorageRange/sizeof(LightGrid))*LightGrid::capacity});
    result.applicationName = device.applicationName;
    result.requestedRenderScale = impl->primary.requestedScale;
    result.renderScale = impl->primary.renderScale;
    result.temporalAA = bool(impl->temporal);
    result.surfaceCache = usesSurfaceCache();
    result.pathTracingAvailable = canPathTrace();
    result.pathTracingActive = impl->primary.reference;
    result.timestamps = device.timestampBits != 0;
    result.memoryBudget = device.reportsBudget();
    return result;
}

SceneStats Renderer::sceneStats() const { return impl->primary.stats; }

std::optional<PickResult> Renderer::pollPick() {
    impl->device.faults.requireActive();
    auto checkFrames = [&](ViewportState& vp) {
        for (auto& frame : vp.frames) {
            if (!frame.pick.pending) continue;
            const auto status = vkGetFenceStatus(impl->gpu,frame.completed);
            if (status == VK_NOT_READY) continue;
            impl->device.faults.check(status,"Poll pick completion");
            frame.display.reset();
            impl->cache.completeThrough(frame.submission);
            frame.pick.resolve(impl->device);
        }
    };
    checkFrames(impl->primary);
    for (auto& vp : impl->viewports) checkFrames(*vp);
    return graphics->picks.poll();
}

TextureStats Renderer::textureStats() const {
    const auto& materials = impl->materials;
    if (materials.stream) {
        auto result = materials.stream->stats();
        const auto native=materials.stream->nativeCount();
        if (native) {
            result.capacity=result.capacity+native-uint32_t(native==result.layers);
            result.slots=result.slots+native-uint32_t(native==result.layers);
            result.resident+=native;
            result.pinned+=native;
            result.wanted+=native;
        }
        result.feedback = bool(impl->feedback);
        return result;
    }
    TextureStats result;
    result.layers = result.slots = result.capacity = result.resident = result.wanted = materials.layerCount;
    return result;
}

bool Renderer::textureResident(uint32_t layer) const {
    return textureDetail(layer) == TextureDetail::Full;
}

TextureDetail Renderer::textureDetail(uint32_t layer) const {
    const auto& materials = impl->materials;
    if (layer >= materials.layerCount) throw std::out_of_range("Invalid texture layer");
    return materials.stream ? materials.stream->detail(layer) : TextureDetail::Full;
}

void Renderer::retryTextures() {
    if (auto& stream = impl->materials.stream) stream->retryFailed();
}

std::vector<FrameBufferMemory> Renderer::frameBuffers() const {
    std::vector<FrameBufferMemory> result;
    std::unordered_set<VmaAllocation> seen;
    auto buffer=[&](std::string name,const vk::Buffer& value) {
        if (!value.allocation || !seen.insert(value.allocation).second) return;
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(impl->device.allocator,value.allocation,&info);
        result.push_back({std::move(name),info.size});
    };
    auto snapshot=[&](const std::string& path,const vk::RaySnapshot* world) {
        if (!world) return;
        buffer(path+"rayInstances",world->instances);
        buffer(path+"rayTop",world->top.storage);
        for (size_t i=0;i<world->projected.size();++i)
            buffer(path+"rayProjected"+std::to_string(i),world->projected[i].mesh.bottom.storage);
    };
    buffer("readback",impl->pixels);
    buffer("readbackSpare",impl->sparePixels);
    if (const auto* upload=impl->materials.pendingPatch()) buffer("texturePatch",*upload);
    auto account=[&](const ViewportState& vp,size_t view) {
        if (!vp.targetPlan) return;
        const auto key="view"+std::to_string(view)+"/";
        buffer(key+"gather",vp.gatherWork);
        for (size_t slot=0;slot<vp.frames.size();++slot) {
            const auto& frame=vp.frames[slot];
            const auto path=key+"slot"+std::to_string(slot)+"/";
            buffer(path+"instances",frame.sceneData.instances);
            buffer(path+"materials",frame.sceneData.materials);
            buffer(path+"lights",frame.sceneData.lights);
            buffer(path+"emitters",frame.sceneData.emitters);
            buffer(path+"textureUpload",frame.textureUpload);
            buffer(path+"textureFeedback",frame.feedback.readback);
            if (const auto* counters=frame.profiler.gatherReadback()) buffer(path+"gatherCounters",*counters);
            buffer(path+"indirectCandidates",frame.indirect.candidatesBuffer());
            buffer(path+"indirectGroups",frame.indirect.groupsBuffer());
            buffer(path+"indirectCommands",frame.indirect.commands);
            buffer(path+"indirectReadback",frame.indirect.readback);
            buffer(path+"deferredCamera",frame.deferred.camera);
            buffer(path+"deferredPackets",frame.deferred.packets);
            buffer(path+"poseUpload",frame.pose.upload);
            buffer(path+"poseJoints",frame.pose.joints);
            buffer(path+"poseTasks",frame.pose.tasks);
            buffer(path+"pickReadback",frame.pick.readback);
            buffer(path+"rayScratch",frame.rays.scratch);
            snapshot(path,frame.rays.snapshot.get());
            buffer(path+"surfaceMap",frame.surfaces.mapping);
            buffer(path+"particleEmitters",frame.particles.emitters);
            buffer(path+"particleSprites",frame.particles.sprites);
            buffer(path+"canvasQuads",frame.canvas.quads);
            buffer(path+"canvasMasks",frame.canvas.masks);
        }
    };
    account(impl->primary,0);
    for (size_t i=0;i<impl->viewports.size();++i) account(*impl->viewports[i],i+1);
    snapshot("spare/",impl->tracing.spareSnapshot());
    return result;
}

MemorySummary Renderer::memorySummary() const {
    MemorySummary result;
    if (impl->primary.targetPlan) {
        result.rasterWidth = impl->primary.rasterSize.width;
        result.rasterHeight = impl->primary.rasterSize.height;
    }
    // Scene, material and staging allocations change independently of the
    // frame targets. Always read live allocator totals for all heaps.
    result.allocatedBytes = vk::activeAllocationBytes(impl->device);
    result.transientBytes = impl->primary.targetMemory(impl->device.allocator);
    for (const auto& vp : impl->viewports)
        result.transientBytes += vp->targetMemory(impl->device.allocator);
    return result;
}

MemoryStats Renderer::memoryStats() const {
    auto result = impl->device.memoryStats();
    result.frameLeases=impl->frameLeases();
    if (impl->primary.targetPlan) {
        result.width = impl->primary.extent.width;
        result.height = impl->primary.extent.height;
        result.rasterWidth = impl->primary.rasterSize.width;
        result.rasterHeight = impl->primary.rasterSize.height;
    }
    auto account = [&](const ViewportState& vp) {
        if (!vp.targetPlan) return;
        result.transientBytes += vp.targetMemory(impl->device.allocator,&result);
        if (vp.gatherWork.allocation) {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(impl->device.allocator,vp.gatherWork.allocation,&info);
            result.rayQueueBytes += info.size;
        }
    };
    account(impl->primary);
    for (const auto& vp : impl->viewports) account(*vp);
    return result;
}

unsigned Renderer::validationErrors() { return vk::errors.load(); }

} // namespace cosmic
