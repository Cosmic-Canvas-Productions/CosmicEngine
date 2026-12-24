#pragma once

#include "Device.hpp"
#include "Sky.hpp"
#include <Renderer/Renderer.hpp>
#include <Renderer/TextureQueue.hpp>
#include <Assets/Environment.hpp>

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
    explicit Materials(Device& owner);
    Materials(const Materials&) = delete;
    ~Materials();
    void init(PipelineBatch& batch, const Geometry& geometry, bool atmosphere, bool clouds, bool sunMap,
              std::shared_ptr<LightingMaps> reuse = {}, VoxelLighting* voxels = nullptr, bool liveEffects = false);
    std::unique_ptr<Sky> prepareSky(PipelineBatch& batch, bool atmosphere, bool clouds) const;
    void installSky(std::unique_ptr<Sky> next) noexcept;
    Sky& sky() { return *physical; }
    const Sky& sky() const { return *physical; }
    // At most two outstanding transfers, each to disjoint array layers.
    // Reclaim each slot only when its own fence signals.
    uint64_t prepareLayers(const Geometry& geometry, uint64_t byteLimit);
    void finishLayers() { collectLayers(true); }
    bool layersReady() const noexcept { return layerCount && uploaded==2ull*layerCount && !loading[0] && !loading[1]; }
    void recordShadow(VkCommandBuffer cmd, VkBuffer vertices, VkBuffer indices, std::span<const Draw> draws,
                      VkPipelineLayout sceneLayout, VkDescriptorSet sceneData);
    std::unique_ptr<streaming::TextureQueue> stream;
    void upload(VkCommandBuffer cmd, VkBuffer staging, const streaming::TextureQueue::Chunk& chunk) const;
    void preload();
    void replace(std::span<const TexturePatch> patches);
    // At most one submitted staging buffer. Retire on a later frame,
    // after a capture, or when the renderer has drained its queue.
    void collectPatch() { if (pending) retirePatch(false); }
    VkDeviceSize stagingBytes() const;
    VkImage shadowImage() const { return shadow.handle; }

    VkDescriptorSetLayout layout{};
    VkDescriptorSet set{};
    VkPipeline shadowPipeline{}, cutoutShadow{};
    Environment::Header environment;
    std::shared_ptr<LightingMaps> lighting;
    uint32_t layerCount{};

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
    uint64_t uploaded{};
    uint32_t colorSide{}, surfaceSide{};
    VkDescriptorPool pool{};
    VkSampler sampler{}, depthSampler{}, skySampler{};
    Image color, surface, shadow, lowColor, lowSurface, halfColor, halfSurface, opacity;
    uint32_t shadowSide{};
};

} // namespace cosmic::vk
