#pragma once

#include "Device.hpp"

namespace cosmic::vk {

struct DefocusTargets {
    Image bounds, foreground, background, result;
    VkExtent2D extent{}, tiles{};
    uint32_t scale{};
    void allocate(TargetBatch& device, VkExtent2D size, RayQuality quality);
    void destroy(Device& device);
};

// The reconstruction reads a pinhole view with linear depth in alpha,
// after temporal reconstruction and before the light meter and bloom.
class Defocus {
public:
    RayQuality quality{};
    explicit operator bool() const { return resolve != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, uint32_t frames, RayQuality preset);
    VkDescriptorSet allocate(Device& device) const;
    void bind(Device& device, VkDescriptorSet set, VkSampler sampler,
              const DefocusTargets& targets, const Image& pinhole) const;
    void record(VkCommandBuffer cmd, VkDescriptorSet set, uint32_t operation,
                VkExtent2D size, const DefocusTargets& targets, const View& view) const;
    void destroy(Device& device);

private:
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline reduce{}, scatter{}, resolve{};
};

} // namespace cosmic::vk
