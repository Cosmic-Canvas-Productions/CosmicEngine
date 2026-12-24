#include "Fullscreen.hpp"
#include "FrameGraph.hpp"
#include <stdexcept>

namespace cosmic::vk {

void fullscreen(VkCommandBuffer cmd, VkExtent2D extent, std::span<const VkImageView> outputs,
                VkPipeline pipeline, VkPipeline overlay) {
    std::array<VkRenderingAttachmentInfo, 8> colors{};
    if (outputs.empty() || outputs.size() > colors.size())
        throw std::invalid_argument("Invalid number of fullscreen targets");
    for (size_t i = 0; i < outputs.size(); ++i) {
        auto& color = colors[i];
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = outputs[i];
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = uint32_t(outputs.size());
    rendering.pColorAttachments = colors.data();
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    if (overlay) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, overlay);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vkCmdEndRendering(cmd);
}

void prepareSample(VkCommandBuffer cmd, VkImage image, uint32_t level, rg::Access before, rg::Access after,
                   VkImageAspectFlags aspect) {
    const auto src = scope(before);
    const auto dst = scope(after);
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = src.stage;
    barrier.srcAccessMask = src.access;
    barrier.oldLayout = src.layout;
    barrier.dstStageMask = dst.stage;
    barrier.dstAccessMask = dst.access;
    barrier.newLayout = dst.layout;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, level, 1, 0, 1};
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &info);
}
} // namespace cosmic::vk
