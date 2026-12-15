#pragma once

#include "Device.hpp"
#include "Sky.hpp"
#include <Renderer/Renderer.hpp>
#include <Renderer/TextureQueue.hpp>
#include <Assets/Environment.hpp>

namespace cosmic::vk {

// Textures and the persistent sun shadow survive swapchain resizes.
class Materials {
public:
    explicit Materials(Device& owner);
    Materials(const Materials&) = delete;
    ~Materials();
    void init(const Geometry& geometry, bool atmosphere, bool clouds, bool sunMap);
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
    uint32_t layerCount{};
    Sky physical;

private:
    Device& device;
    struct PatchUpload;
    std::unique_ptr<PatchUpload> pending;
    void retirePatch(bool wait);
    uint32_t colorSide{}, surfaceSide{};
    VkDescriptorPool pool{};
    VkSampler sampler{}, depthSampler{}, skySampler{};
    Image color, surface, shadow, sky, brdf, lowColor, lowSurface, halfColor, halfSurface, opacity;
};

} // namespace cosmic::vk
