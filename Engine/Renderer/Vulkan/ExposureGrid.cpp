#include "ExposureGrid.hpp"
#include "PipelineBatch.hpp"
#include "TargetBatch.hpp"
#include "buildExposureCS.h"
#include "filterExposureCS.h"

#include <algorithm>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto passes = ExposureGridTargets::passes;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto writable = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

struct Push {
    VkExtent2D size;
    uint32_t cell, vertical;
    glm::vec2 inverse;
};
static_assert(sizeof(Push) == 24 && offsetof(Push,inverse) == 16);
} // namespace

uint32_t ExposureGridTargets::cellSize(VkExtent2D output, uint32_t maxSide) {
    // About 36 cells per image height. Never let the integer moment
    // accumulator see more than 64^2 samples in a workgroup.
    if (!output.width || !output.height || !maxSide) throw std::invalid_argument("Empty exposure grid");
    const auto fit = (std::max(output.width,output.height)-1)/maxSide + 1;
    if (fit > 64) throw std::invalid_argument("Exposure grid exceeds the device's 3D image limit");
    return std::max(fit, std::clamp((output.height - 1)/36 + 1, 8u, 64u));
}

void ExposureGridTargets::allocate(TargetBatch& device, VkExtent2D output) {
    VkImageFormatProperties image{};
    check(vkGetPhysicalDeviceImageFormatProperties(device.gpu.gpu,hdrFormat,VK_IMAGE_TYPE_3D,
          VK_IMAGE_TILING_OPTIMAL,usage,0,&image), "Query local exposure volume");
    if (image.maxExtent.depth < bins) throw std::invalid_argument("Insufficient depth for the exposure grid");
    cell = cellSize(output,std::min(image.maxExtent.width,image.maxExtent.height));
    size = {(output.width-1)/cell+1, (output.height-1)/cell+1};
    for (auto& volume : volumes)
        device.image(volume,size,hdrFormat,usage,VK_SAMPLE_COUNT_1_BIT,1,bins);
}

void ExposureGridTargets::destroy(Device& device) {
    for (auto& volume : volumes) device.destroy(volume);
    size = {};
    cell = 0;
}

void ExposureGrid::init(Device& device, PipelineBatch& batch, uint32_t frames) {
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(device.gpu,hdrFormat,&format);
    if (!device.indirect.compute || device.limits.maxComputeWorkGroupInvocations < 256 ||
        device.limits.maxComputeWorkGroupSize[0] < 16 || device.limits.maxComputeWorkGroupSize[1] < 16 ||
        !(format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        throw std::invalid_argument("Local exposure requires 16x16 compute groups and filterable FP16 volumes");
    const VkDescriptorSetLayoutBinding inputs[] = {
        {0,sampled,1,compute,nullptr}, {1,writable,1,compute,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(inputs));
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings), "Create exposure grid bindings");
    const VkDescriptorPoolSize descriptors[] = {{sampled,frames*passes}, {writable,frames*passes}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(descriptors));
    create.pPoolSizes = descriptors;
    create.maxSets = frames*passes;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool), "Create exposure grid descriptor pool");

    VkPushConstantRange range{compute,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(device.handle,&pipeline,nullptr,&layout), "Create exposure grid layout");
    batch.compute(build,layout,buildExposureCS,"buildExposure");
    batch.compute(filter,layout,filterExposureCS,"filterExposure");
}

void ExposureGrid::allocate(Device& device, ExposureGridSets& sets) const {
    std::array<VkDescriptorSetLayout,passes> layouts{};
    layouts.fill(bindings);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = passes;
    alloc.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(device.handle,&alloc,sets.data()), "Allocate exposure grid sets");
}

void ExposureGrid::bind(Device& device, const ExposureGridSets& sets, VkSampler sampler,
                        const ExposureGridTargets& grid, const Image& source) const {
    std::array<VkWriteDescriptorSet,2*passes> writes{};
    std::array<VkDescriptorImageInfo,2*passes> images{};
    for (uint32_t i = 0; i < passes; ++i) {
        const auto& input = i == 0 ? source : grid.volumes[i-1];
        images[2*i] = {sampler,input.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        images[2*i+1] = {VK_NULL_HANDLE,grid.volumes[i].view,VK_IMAGE_LAYOUT_GENERAL};
        for (uint32_t channel = 0; channel < 2; ++channel) {
            auto& w = writes[2*i+channel];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[i];
            w.dstBinding = channel;
            w.descriptorCount = 1;
            w.descriptorType = channel ? writable : sampled;
            w.pImageInfo = &images[2*i+channel];
        }
    }
    vkUpdateDescriptorSets(device.handle,uint32_t(writes.size()),writes.data(),0,nullptr);
}

void ExposureGrid::record(VkCommandBuffer cmd, const ExposureGridSets& sets, uint32_t index,
                          VkExtent2D output, const ExposureGridTargets& grid) const {
    const auto size = grid.size;
    const Push push{index == 0 ? output : size,grid.cell,uint32_t(index == 2),
                    {1.f/size.width,1.f/size.height}};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&sets[index],0,nullptr);
    vkCmdPushConstants(cmd,layout,compute,0,sizeof(push),&push);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,index == 0 ? build : filter);
    if (index == 0) vkCmdDispatch(cmd,size.width,size.height,1);
    else vkCmdDispatch(cmd,(size.width+7)/8,(size.height+7)/8,ExposureGridTargets::bins);
}

void ExposureGrid::destroy(Device& device) {
    vkDestroyPipeline(device.handle,filter,nullptr);
    vkDestroyPipeline(device.handle,build,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
}
} // namespace cosmic::vk
