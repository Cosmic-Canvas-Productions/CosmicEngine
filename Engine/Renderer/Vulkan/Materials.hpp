#pragma once

#include "Device.hpp"
#include "Sky.hpp"
#include "WorkingLayers.hpp"
#include <Renderer/Renderer.hpp>
#include <Renderer/TextureQueue.hpp>
#include <Assets/Environment.hpp>
#include <array>

namespace cosmic::vk {
class VoxelLighting;

// Immutable after setup. Descriptor sets, samplers, shadows and dynamic
// atmosphere remain per binding. The renderer drains before last release.
struct LightingMaps final {
    explicit LightingMaps(Device& owner) : device(owner) {}
    LightingMaps(const LightingMaps&)=delete;
    ~LightingMaps() {
        device.destroy(distribution);
        device.destroy(sky);
        device.destroy(brdf);
    }
    Device& device;
    Environment::Header header{};
    Image sky,brdf;
    Buffer distribution;
};

// Textures and the persistent sun shadow survive swapchain resizes.
class Materials {
public:
    enum class NativeUsage { Sampled, DirectoryOnly };
    explicit Materials(Device& owner);
    Materials(const Materials&) = delete;
    ~Materials();
    void init(PipelineBatch& batch, const Geometry& geometry, bool atmosphere, bool clouds, bool sunMap,
              std::shared_ptr<LightingMaps> reuse = {}, VoxelLighting* voxels = nullptr, bool liveEffects = false,
              GeometryUpload* staging=nullptr, NativeUsage usage=NativeUsage::Sampled);
    std::unique_ptr<Sky> prepareSky(PipelineBatch& batch, bool atmosphere, bool clouds) const;
    void installSky(std::unique_ptr<Sky> next) noexcept;
    std::shared_ptr<LightingMaps> prepareLighting(const Environment& source);
    void installLighting(std::shared_ptr<LightingMaps> next) noexcept;
    Sky& sky() { return *physical; }
    const Sky& sky() const { return *physical; }
    // At most two queued batches. Consecutive row ranges share the
    // renderer queue and each staging slot has its own completion fence.
    uint64_t prepareLayers(const Geometry& geometry, uint64_t byteLimit);
    static uint64_t vertexColorBytes(const Geometry& geometry);
    VkBuffer attributeBuffer() const { return vertexColors.handle; }
    const WorkingLayers& workingLayers() const { return working; }
    std::span<const uint32_t> placementCounts() const { return poseTransforms; }
    std::span<const uint32_t> tangentRows() const { return tangentStarts; }
    std::span<const uint32_t> colorRows() const { return colorStarts; }
    std::span<const uint32_t> uvRows() const { return uvStarts; }
    void finishLayers() { collectLayers(true); }
    bool layersReady() const noexcept { return layerCount && uploaded==uploadCount() && !loading[0] && !loading[1]; }
    void recordShadow(VkCommandBuffer cmd, VkBuffer vertices, VkBuffer indices, std::span<const Draw> draws,
                      VkPipelineLayout sceneLayout, VkDescriptorSet sceneData);
    std::unique_ptr<streaming::TextureQueue> stream;
    void upload(VkCommandBuffer cmd, VkBuffer staging, const streaming::TextureQueue::Chunk& chunk) const;
    void preload();
    void replace(std::span<const TexturePatch> patches);
    bool combineTransmission(uint32_t layer,bool dualSource) const noexcept;
    // At most one submitted staging buffer. Retire on a later frame,
    // after a capture, or when the renderer has drained its queue.
    void collectPatch() { if (pending) retirePatch(false); }
    VkDeviceSize stagingBytes() const;
    const Buffer* pendingPatch() const noexcept;
    VkImage shadowImage() const { return shadow.handle; }

    VkDescriptorSetLayout layout{};
    VkDescriptorSet set{};
    VkPipeline shadowPipeline{}, cutoutShadow{};
    Environment::Header environment;
    std::shared_ptr<LightingMaps> lighting;
    uint32_t layerCount{}, lightingCount{};

private:
    std::unique_ptr<Sky> physical=std::make_unique<Sky>();
    void bindSky() const noexcept;
    Device& device;
    struct PatchUpload;
    std::unique_ptr<PatchUpload> pending;
    std::unique_ptr<PatchUpload> loading[2];
    void collectLayers(bool wait);
    void retirePatch(bool wait);
    void describe(const Geometry& geometry);
    void uploadVertexColors(const Geometry& geometry,GeometryUpload* staging);
    void uploadNative(const Geometry& geometry,GeometryUpload* staging);
    NativeUsage nativeUsage=NativeUsage::Sampled;
    Image nativeImages[2]; // Linear data and sRGB color
    std::array<uint32_t,2> nativePages{};
    Buffer nativeDirectory;
    std::vector<glm::uvec4> nativeRows;
    std::vector<uint32_t> poseTransforms;
    void bindNative() const noexcept;
    Buffer vertexColors;
    std::vector<uint32_t> tangentStarts, colorStarts, uvStarts;
    WorkingLayers working;
    uint64_t uploadCount() const { return 2ull*working.uploadCount()+lightingCount; }
    uint64_t uploaded{};
    uint32_t uploadedRows{},colorSide{},surfaceSide{},lightingSide{};
    bool streamingTails{};
    VkDescriptorPool pool{};
    VkSampler sampler{}, depthSampler{}, skySampler{};
    Image color, surface, surfaceLighting, shadow, lowColor, lowSurface, halfColor, halfSurface, opacity;
    uint32_t shadowSide{};
};

} // namespace cosmic::vk
