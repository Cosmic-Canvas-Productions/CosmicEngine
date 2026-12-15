#pragma once

#include "Device.hpp"

namespace cosmic::vk {
class PipelineBatch;
struct Targets;

// Streaming edits to standard overlays only affect the final camera
// color. Keep the receiver's illumination, motion and depth untouched.
struct DecalHistory {
    struct Region {
        MeshRange mesh;
        uint32_t instance, samples;
    };
    using Regions = std::vector<Region>;
    VkPipeline pipeline{};
    explicit operator bool() const { return pipeline != VK_NULL_HANDLE; }

    void init(Device& device, PipelineBatch& batch, VkPipelineLayout layout);
    static void prepare(Regions& regions, std::span<const Draw> draws, const RenderScene& scene,
                        std::span<const uint8_t> ages, bool stationary);
    void record(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet scene,
                VkBuffer vertices, VkBuffer indices, const glm::mat4& camera, VkExtent2D extent,
                const Targets& targets, std::span<const Region> regions) const;
};
} // namespace cosmic::vk
