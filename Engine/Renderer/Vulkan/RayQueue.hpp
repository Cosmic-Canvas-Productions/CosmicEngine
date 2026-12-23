#pragma once

#include "Device.hpp"
#include <algorithm>

namespace cosmic::vk {

// Transient ray lists live inside the indirect lighting pass. The two
// fenced frame slots own separate scratch buffers. Reuse fixed-size
// regions within a frame so the memory bound also holds at 4K and above.
struct RayQueue {
    static constexpr uint32_t width = 2048, height = 1024;
    // GroupedGather.slang embeds both budgets in the local x field.
    // Tile reuse additionally relies on a 16x16-aligned origin.
    static_assert(width <= (1u << 14) && height <= (1u << 16) && width%16 == 0 && height%16 == 0);
    static constexpr VkDeviceSize bytes(VkExtent2D extent) {
        return 16ull + 8ull * std::min(width,extent.width) * std::min(height,extent.height);
    }

    static bool supported(const Device& device, const RayShaders& shaders, uint32_t sceneBuffers);
    explicit operator bool() const { return layout != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> sets, const RayShaders& shaders);
    void record(VkCommandBuffer cmd, VkExtent2D extent, VkBuffer work, const glm::mat4& camera, const View& view,
                std::span<const VkDescriptorSet> sets, bool layered) const;
    void destroy(Device& device);

private:
    VkPipelineLayout layout{};
    VkPipeline classify{}, broad{}, base{}, film{};
};

} // namespace cosmic::vk
