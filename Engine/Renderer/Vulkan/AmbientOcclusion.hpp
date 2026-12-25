#pragma once

#include "Device.hpp"
#include <algorithm>
#include <bit>

namespace cosmic::vk {

inline constexpr VkFormat pyramidFormat = VK_FORMAT_R32G32_SFLOAT;
inline constexpr VkFormat ambientFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr uint32_t levelCount(VkExtent2D extent) {
    return std::bit_width(std::max(extent.width, extent.height));
}

struct AmbientTargets {
    Image pyramid, raw, spatial, history;
    std::vector<VkImageView> levels;
    std::vector<VkDescriptorSet> inputs;
    VkDescriptorPool pool{};

    void allocatePyramid(TargetBatch& device, VkExtent2D extent);
    void bindPyramid(Device& device, VkDescriptorSetLayout layout, VkImageView depth);
    void destroy(Device& device);
};

struct AmbientOcclusion {
    AmbientMode mode = AmbientMode::Off;
    float radius{};
    VkDescriptorSetLayout inputLayout{};
    VkPipelineLayout pyramidLayout{};
    VkPipeline reduce{}, horizons{}, filter{}, temporal{};

    void init(Device& device, VkPipelineLayout scene, AmbientMode requested, float meters);
    void destroy(Device& device);
    void initializeHistory(VkCommandBuffer cmd, const Image& current, const Image& previous) const;
    void build(VkCommandBuffer cmd, VkExtent2D extent, const AmbientTargets& targets,
               const glm::mat4& camera, CameraProjection projection) const;
    void draw(VkCommandBuffer cmd, VkExtent2D extent, VkPipelineLayout scene, VkDescriptorSet set,
              const View& view, uint32_t phase, VkPipeline pipeline, VkImageView output) const;
};

} // namespace cosmic::vk
