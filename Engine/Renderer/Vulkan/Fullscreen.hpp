#pragma once

#include <Renderer/RenderGraph.hpp>
#include <vulkan/vulkan.h>
#include <span>

namespace cosmic::vk {
void fullscreen(VkCommandBuffer cmd, VkExtent2D extent, std::span<const VkImageView> outputs,
                VkPipeline pipeline, VkPipeline overlay = VK_NULL_HANDLE);
inline void fullscreen(VkCommandBuffer cmd, VkExtent2D extent, VkImageView output, VkPipeline pipeline) {
    fullscreen(cmd, extent, {&output, 1}, pipeline);
}
void prepareSample(VkCommandBuffer cmd, VkImage image, uint32_t level, rg::Access before,
                   rg::Access after = rg::Access::Sampled, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
} // namespace cosmic::vk
