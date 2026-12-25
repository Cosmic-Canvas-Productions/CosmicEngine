#include "Defocus.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "Fullscreen.hpp"
#include "defocusVS.h"
#include "defocusBoundsPS.h"
#include "defocusPS.h"
#include "defocusResolvePS.h"
#include "fullscreenVS.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cosmic::vk {
namespace {
constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
struct Push {
    glm::uvec2 size;
    glm::vec2 texel;
    float scale, pupilScale, focusPower, limit;
    glm::vec2 stretch;
    float vertexRadius, invApothem, rotation, sectors, side;
    uint32_t block;
    glm::vec4 interval;
    float farClip;
    uint32_t orthographic;
};
static_assert(sizeof(Push) == 88 && offsetof(Push,side) == 56);
} // namespace

void DefocusTargets::allocate(TargetBatch& device, VkExtent2D size, RayQuality quality) {
    const uint32_t maximum = quality == RayQuality::Ultra ? 1920 : quality == RayQuality::High ? 960 : 512;
    scale = std::max(size.width,size.height) <= maximum ? 1u : 2u;
    extent = {(size.width+scale-1)/scale,(size.height+scale-1)/scale};
    constexpr auto flags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    tiles = {(size.width+15)/16,(size.height+15)/16};
    device.image(bounds,tiles,hdrFormat,flags,VK_SAMPLE_COUNT_1_BIT);
    device.image(foreground,extent,device.cameraFormat,flags,VK_SAMPLE_COUNT_1_BIT);
    device.image(background,extent,device.cameraFormat,flags,VK_SAMPLE_COUNT_1_BIT);
    device.image(result,size,device.cameraFormat,flags | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT);
}

void DefocusTargets::destroy(Device& device) {
    device.destroy(bounds);
    device.destroy(result);
    device.destroy(foreground);
    device.destroy(background);
}

void Defocus::init(Device& device, PipelineBatch& batch, uint32_t frames, RayQuality preset) {
    quality = preset;
    VkDescriptorSetLayoutBinding entries[] = {
        {0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,stages,nullptr},
        {1,sampled,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {2,sampled,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(entries));
    info.pBindings = entries;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create defocus bindings");
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,2*frames},{sampled,2*frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(sizes));
    create.pPoolSizes = sizes;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create defocus pool");
    VkPushConstantRange range{stages,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo pipe{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipe.setLayoutCount = 1;
    pipe.pSetLayouts = &bindings;
    pipe.pushConstantRangeCount = 1;
    pipe.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle,&pipe,nullptr,&layout),"Create defocus layout");
    batch.graphics(reduce,layout,hdrFormat,{fullscreenVS,defocusBoundsPS},Raster::Display,{},"defocusBounds");
    batch.graphics(scatter,layout,device.cameraFormat,{defocusVS,defocusPS},Raster::Scatter,{},"defocus");
    batch.graphics(resolve,layout,device.cameraFormat,{fullscreenVS,defocusResolvePS},Raster::Display,{},"defocusResolve");
}

VkDescriptorSet Defocus::allocate(Device& device) const {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    VkDescriptorSet result{};
    check(vkAllocateDescriptorSets(device.handle,&alloc,&result),"Allocate defocus set");
    return result;
}

void Defocus::bind(Device& device, VkDescriptorSet set, VkSampler sampler,
                   const DefocusTargets& targets, const Image& pinhole) const {
    constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo images[] = {
        {VK_NULL_HANDLE,pinhole.view,read},{sampler,targets.foreground.view,read},{sampler,targets.background.view,read},
        {VK_NULL_HANDLE,targets.bounds.view,read}
    };
    VkWriteDescriptorSet writes[std::size(images)]{};
    for (uint32_t i = 0; i < std::size(images); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = (i == 1 || i == 2) ? sampled : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        w.pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(writes)),writes,0,nullptr);
}

void Defocus::record(VkCommandBuffer cmd, VkDescriptorSet set, uint32_t operation, VkExtent2D size,
                     const DefocusTargets& targets, const View& view) const {
    constexpr float pi = std::numbers::pi_v<float>;
    const auto extent = targets.extent;
    const auto& iris = view.iris;
    const float stretch = std::sqrt(iris.aspect);
    const float radius = iris.circumradius();
    const float limit = quality == RayQuality::Balanced ? 24.f : quality == RayQuality::High ? 48.f : 64.f;
    Push push{{size.width,size.height},{1.f/extent.width,1.f/extent.height},float(targets.scale),
        view.apertureRadius*.5f*size.height/view.imageHalfHeight(float(size.width)/size.height),1/view.focusDistance,
        limit,{stretch,1/stretch},radius,iris.blades ? 1/(radius*std::cos(pi/iris.blades)) : 1,
        iris.rotation,iris.blades/(2*pi),operation == 1 ? -1.f : 1.f,targets.scale,{},view.farClip,uint32_t(view.orthographicHeight>0)};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,nullptr);
    if (operation == 0) {
        vkCmdPushConstants(cmd,layout,stages,0,sizeof(push),&push);
        fullscreen(cmd,targets.tiles,targets.bounds.view,reduce);
        return;
    }
    if (operation == 3) {
        vkCmdPushConstants(cmd,layout,stages,0,sizeof(push),&push);
        fullscreen(cmd,size,targets.result.view,resolve);
        return;
    }

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = operation == 1 ? targets.foreground.view : targets.background.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd,&rendering);
    const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&rendering.renderArea);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,scatter);
    const float bound = std::min(limit,push.pupilScale*(operation == 1 ? 20.f-push.focusPower : push.focusPower));
    // Adjacent bands partition the energy continuously. At 2x reduction
    // the final band visits 16x16 sensor samples in a single primitive.
    const glm::vec2 spans[] = {{0.55f/push.scale,1.3f},{2.8f,4.4f},{5,7.5f},{12,17},{100,101}};
    for (uint32_t level = 0; level < 4; ++level) {
        if (bound <= spans[level].x*push.scale) break;
        push.interval = {spans[level],spans[level+1]};
        push.block = targets.scale << level;
        const auto across = (size.width+push.block-1)/push.block;
        const auto down = (size.height+push.block-1)/push.block;
        vkCmdPushConstants(cmd,layout,stages,0,sizeof(push),&push);
        vkCmdDraw(cmd,4,across*down,0,0);
    }
    vkCmdEndRendering(cmd);
}

void Defocus::destroy(Device& device) {
    vkDestroyPipeline(device.handle,reduce,nullptr);
    vkDestroyPipeline(device.handle,scatter,nullptr);
    vkDestroyPipeline(device.handle,resolve,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
}
} // namespace cosmic::vk
