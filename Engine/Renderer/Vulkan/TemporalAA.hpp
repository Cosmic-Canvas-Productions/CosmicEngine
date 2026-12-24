#pragma once

#include "Device.hpp"

namespace cosmic::vk {
struct Targets;

struct TemporalAA {
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline native{}, upscale{};
    explicit operator bool() const { return native != VK_NULL_HANDLE; }

    static VkExtent2D rasterSize(VkExtent2D output, float scale);
    static glm::vec2 sample(uint32_t phase, bool scaled = false);
    static glm::mat4 jitter(const glm::mat4& camera, glm::vec2 offset, VkExtent2D extent);
    void init(Device& device, uint32_t frames);
    VkDescriptorSet allocate(Device& device);
    void bind(Device& device, VkDescriptorSet set, VkSampler sampler, const Targets& targets,
              const Targets& previous) const;
    void record(VkCommandBuffer cmd, VkDescriptorSet set, const Targets& targets, VkExtent2D extent,
                VkExtent2D raster,
                const glm::mat4& current, const glm::mat4& previous, uint32_t phase, float gain, uint32_t stationary,
                bool motion, float solarTravel, uint32_t overlayRegion, bool decals, float textureResponse) const;
    void destroy(Device& device);
};
} // namespace cosmic::vk
