#pragma once

#include "Device.hpp"
#include <array>

namespace cosmic::vk {

struct ExposureGridTargets {
    static constexpr uint32_t bins = 64, passes = 3;
    std::array<Image, passes> volumes{};
    VkExtent2D size{};
    uint32_t cell{};
    static uint32_t cellSize(VkExtent2D output, uint32_t maxSide);
    void allocate(TargetBatch& device, VkExtent2D output);
    void destroy(Device& device);
};
using ExposureGridSets = std::array<VkDescriptorSet, ExposureGridTargets::passes>;

// Camera-space bilateral grid. No persistent adaptation state or geometry
// input, so it also works on the fully integrated path-traced exposure.
class ExposureGrid {
public:
    explicit operator bool() const { return build != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, uint32_t frames);
    void allocate(Device& device, ExposureGridSets& sets) const;
    void bind(Device& device, const ExposureGridSets& sets, VkSampler sampler,
              const ExposureGridTargets& grid, const Image& source) const;
    void record(VkCommandBuffer cmd, const ExposureGridSets& sets, uint32_t index,
                VkExtent2D output, const ExposureGridTargets& grid) const;
    void destroy(Device& device);
private:
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline build{}, filter{};
};

} // namespace cosmic::vk
