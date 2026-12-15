#include "DecalHistory.hpp"
#include "FrameGraph.hpp"
#include "PipelineBatch.hpp"
#include <Renderer/TextureQueue.hpp>
#include "decalHistoryVS.h"
#include "decalHistoryPS.h"

namespace cosmic::vk {
void DecalHistory::init(Device& device, PipelineBatch& batch, VkPipelineLayout layout) {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(device.gpu,decalAgeFormat,&props);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((props.optimalTilingFeatures & needed) == needed)
        batch.graphics(pipeline,layout,decalAgeFormat,{decalHistoryVS,decalHistoryPS},Raster::DecalHistory);
}

void DecalHistory::prepare(Regions& regions, std::span<const Draw> draws, const RenderScene& scene,
                           std::span<const uint8_t> ages, bool stationary) {
    regions.clear();
    if (ages.empty()) return;
    for (const auto& draw : draws) {
        if (draw.hidden || !draw.alphaBlend || draw.pane || !draw.decal) continue;
        const auto layer = uint32_t(scene.materials()[draw.materialIndex].parameters.x);
        const uint32_t age = ages[layer];
        // Motion only needs a reset on the frame of the change. A locked
        // shot needs its shorter averaging window through convergence.
        if (age == 0 || (stationary && age < streaming::TextureHistory::stable))
            regions.push_back({draw.mesh,draw.instanceSlot,age+1});
    }
}

void DecalHistory::record(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet scene,
                          VkBuffer vertices, VkBuffer indices, const glm::mat4& camera, VkExtent2D extent,
                          const Targets& targets, std::span<const Region> regions) const {
    // When no decal changed the resolve bypasses this binding. The graph
    // still transitions its image to a valid sampled layout.
    if (regions.empty()) return;
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = targets.decalAge.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[0] = 1.f;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = targets.depth.view;
    depth.imageLayout = readOnlyDepth;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd,&rendering);
    const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&rendering.renderArea);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,1,1,&scene,0,nullptr);
    constexpr VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd,0,1,&vertices,&offset);
    vkCmdBindIndexBuffer(cmd,indices,0,VK_INDEX_TYPE_UINT32);
    constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    static_assert(sizeof(camera) == 64);
    vkCmdPushConstants(cmd,layout,stages,0,sizeof(camera),&camera);
    for (const auto& region : regions) {
        vkCmdPushConstants(cmd,layout,stages,sizeof(camera),sizeof(region.samples),&region.samples);
        vkCmdDrawIndexed(cmd,region.mesh.indexCount,1,region.mesh.firstIndex,0,region.instance);
    }
    vkCmdEndRendering(cmd);
}
} // namespace cosmic::vk
