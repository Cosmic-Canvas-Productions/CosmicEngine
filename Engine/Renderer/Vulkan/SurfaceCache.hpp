#pragma once

#include "Device.hpp"
#include "TransportMaterials.hpp"
#include <Assets/SurfaceAtlas.hpp>
#include <Renderer/RenderScene.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/PreparedSurface.hpp>
#include <Renderer/SurfaceRefresh.hpp>
#include <Renderer/TextureQueue.hpp>
#include <array>
#include <memory>
#include <vector>

namespace cosmic::vk {

struct SurfaceAllocation {
    explicit SurfaceAllocation(Device& device) : owner(device) {}
    SurfaceAllocation(const SurfaceAllocation&) = delete;
    SurfaceAllocation& operator=(const SurfaceAllocation&) = delete;
    ~SurfaceAllocation();
    Device& owner;
    uint64_t lastReader{};
    Buffer surfaces;
    std::array<Buffer,2> lighting{};
    // Both histories have the same optional transport scratch suffix.
    uint32_t pathRows{};
};

struct SurfaceFrame {
    uint64_t generation{};
    Buffer mapping;
    size_t entries{};
    bool lookupOnly{}, fullMaterials{};
    uint64_t sceneId{}, revision{};
    uint32_t groups{}, packets{}, texels{}, posed{}, motionCells{}, sunCells{}, rigidBeams{};
};

// Lighting lives independently of the swapchain and camera. Each submission
// reads a completed transport iteration and produces the next one.
class SurfaceCache {
public:
    void init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> sets, const Geometry& geometry,
              const RayShaders& shaders, uint32_t volumeTile, const RendererOptions& options,
              SurfacePlan preparation, bool softwareTracing, GeometryUpload* transfer = nullptr);
    void prepare(Device& device, SurfaceFrame& frame, VkDescriptorSet set, const RenderScene& scene,
                 std::span<const Draw> draws, const Lighting& lighting, const Fog& layer,
                 const streaming::TextureQueue* textures, const LightState* motionHistory, bool heldView);
    // Bind this tick's completed solution to another camera. Keep
    // mapping storage separate because those slots have distinct fences.
    void reuse(Device& device, SurfaceFrame& frame, VkDescriptorSet set, const RenderScene& scene,
               std::span<const Draw> draws, const Lighting& lighting);
    std::optional<RenderProfile> gatherProfile(const RayShaders& shaders) const {
        if (complete && shaders.gatherMaterialMask) return complete->specialized;
        return {};
    }
    void recordMedium(VkCommandBuffer cmd, std::span<const VkDescriptorSet> sets) const;
    enum class Pass { Capture, Lookup, Transport };
    void record(VkCommandBuffer cmd, const SurfaceFrame& frame, std::span<const VkDescriptorSet> sets,
                Pass pass) const;
    // Every camera using the cache reads its current generation, even
    // when another camera was responsible for the transport update.
    void readBy(uint64_t submission) noexcept { storage->lastReader = submission; }
    void refreshMaterials(std::span<const TexturePatch> patches) noexcept;
    void completeThrough(uint64_t submission);
    void submitted(const RenderScene& scene, const SurfaceFrame& frame, SceneStats& stats);
    void destroy(Device& device);
    explicit operator bool() const { return pipelines.update != VK_NULL_HANDLE; }
    bool hasLookup() const { return pipelines.lookup != VK_NULL_HANDLE; }
    VkBuffer surfaceBuffer() const { return storage ? storage->surfaces.handle : VK_NULL_HANDLE; }
    VkBuffer mediumBuffer() const { return medium.handle; }
    VkBuffer output() const { return storage ? storage->lighting[write].handle : VK_NULL_HANDLE; }
    VkBuffer previous() const { return storage ? storage->lighting[1-write].handle : VK_NULL_HANDLE; }
    void restart() { age = 0; }
    // Restarting transport alone retains the material and visibility
    // links. Edits to those inputs require a new capture as well.
    void invalidateCapture() { recapture = true; restart(); }
    void setQuality(RayQuality quality);
    // Called with all readers idle. The next prepare/reuse binds the
    // new probe grid without touching chart data or surface storage.
    void prepareMedium(PipelineBatch& batch, uint32_t volumeTile);
    void setMedium(Device& device, uint32_t volumeTile);
    uint32_t iteration() const { return recapture && !tracking && !solarHistory && !remap && !movingLights ? 0u : age; }
    bool trackingMotion() const { return tracking || cameraOnly; }

private:
    void bind(Device& device, SurfaceFrame& frame, VkDescriptorSet set, bool shared);
    void reserve(Device& device, std::span<const Draw> draws, std::span<const SceneMaterial> materials,
                 bool stationary, bool withReplay);
    enum class Mapping { Tasks, Lookup };
    void map(Device& device, SurfaceFrame& frame, const RenderScene& scene, std::span<const Draw> draws,
             const cards::Changes& changes, const streaming::TextureQueue* textures, bool reserveQueue,
             bool heldView, Mapping mode);
    VkPipelineLayout layout{};
    VkPipeline probeUpdate{}, selectReceivers{};
    std::vector<uint32_t> mediumCode;
    struct Pipelines {
        VkPipeline capture{}, lookup{}, update{}, trace{}, resolve{};
        bool residentResolve{};
    } pipelines;
    struct CompletePrograms {
        TransportMaterials eligibility;
        RenderProfile specialized;
        std::vector<uint32_t> captureCode, lookupCode, updateCode, traceCode, resolveCode;
        Pipelines pipelines;
    };
    std::optional<CompletePrograms> complete;
    std::vector<SurfaceAtlas::Range> ranges;
    Buffer atlasData, medium;
    uint32_t dimension{};
    std::unique_ptr<SurfaceAllocation> storage;
    std::vector<std::unique_ptr<SurfaceAllocation>> retired;
    uint64_t generation{}, completed{};
    bool allowLinks{}, software{}, selectInvalidated{};
    bool allowShadowReplay{}, shadowReplay{};
    uint32_t replayOffset{};
    bool allowStationary{}, attemptedStationary{}, reuseStationary{};
    uint32_t stationaryOffset{}, stationaryCount{};
    uint32_t samples{}, pages{};
    uint64_t budget{}, requested{}, atlasBytes{};
    uint32_t capacity{}, write{}, age{};
    uint32_t period{1}, warmup{}, fixedPeriod{1};
    bool previousStatic{};
    bool adaptiveBounces{};
    // The full work list stays stable for transport. A second span in
    // this frame's mapping can override it for the direct capture pass.
    struct Selection {
        uint32_t first{}, groups{}, texels{};
        bool partial{};
    } selection;
    std::shared_ptr<const cards::SurfaceLookup> lookup;
    std::vector<cards::Pose> poses, pending;
    cards::CaptureKey captured;
    uint64_t movingLights{};
    bool refineLights{}, compact{};
    bool local{}, tracking{}, cameraOnly{}, replay{}, mixedReplay{}, clipSources{};
    uint32_t linkOffset{}, lampRays{};
    // The direct estimator has its own short retention test. Give High
    // two full eight-ray cycles before adapting weak moving sources.
    bool adaptiveLamps() const {
        return adaptiveBounces && poseHistory && lampRays >= 4 && age >= (lampRays == 4 ? 12u : 16u);
    }
    bool sampledLast{}, settle{}, solarOnly{}, poseHistory{};
    uint32_t solarHistory{};
    bool recapture = true;
    bool remap{};
    uint64_t textureRevision{}, pendingTextures{};
    uint64_t revision{};
    LightState illumination;
    Fog fog{};
};

} // namespace cosmic::vk
