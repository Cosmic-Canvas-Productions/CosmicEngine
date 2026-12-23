#pragma once

#include "ExposureGrid.hpp"
#include <array>

namespace cosmic::vk {

// Independent images let the graph schedule every downsample and
// reconstruction step, including odd dimensions and the 1x1 tail.
struct OpticalTargets {
    static constexpr uint32_t levels = 7, passes = 2 * levels;
    // The sentinel 'passes' selects the original resolved HDR frame.
    static constexpr std::array<uint32_t, 2> sources(uint32_t i) {
        if (i == passes - 1) return {passes, i - 1};
        if (i == 0) return {passes, passes};
        return {i - 1, i < levels ? i - 1 : passes - 2 - i};
    }
    ExposureGridTargets grid;
    std::array<Image, passes> images{};
    std::array<VkExtent2D, passes> extents{};
    const Image& result() const { return images.back(); }
    void allocate(TargetBatch& device, VkExtent2D size);
    void destroy(Device& device);
};
using OpticalSets = std::array<VkDescriptorSet, OpticalTargets::passes>;

class Optics {
public:
    explicit operator bool() const { return resolve != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, uint32_t frames, bool metered, bool local);
    void allocate(Device& device, OpticalSets& sets) const;
    void bind(Device& device, const OpticalSets& sets, VkSampler sampler,
              const OpticalTargets& targets, const Image& scene, VkBuffer exposure) const;
    void record(VkCommandBuffer cmd, const OpticalSets& sets, const OpticalTargets& targets,
                uint32_t index, const View& view, bool temporal) const;
    void destroy(Device& device);

    static void validate(const Lens& settings);
    static glm::mat3 balance(const Lens& settings);
    static float coarseWeight(uint32_t level, float halfEnergyPixels);
private:
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline reduce{}, expand{}, resolve{};
};

} // namespace cosmic::vk
