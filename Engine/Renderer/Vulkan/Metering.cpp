#include "Metering.hpp"
#include "PipelineBatch.hpp"
#include "adaptCS.h"
#include "meterCS.h"
#include "resetMeterCS.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
struct Push {
    VkExtent2D extent;
    uint32_t reset;
    float dt;
    glm::vec4 light, range;
    float speedUp, speedDown;
    uint32_t manual;
};
static_assert(sizeof(Push) == 60 && offsetof(Push, speedUp) == 48);
} // namespace

void Metering::validate(const ExposureMeter& meter, float delta) {
    if (!(meter.minEV >= -10 && meter.maxEV <= 30 && meter.minEV <= meter.maxEV &&
          meter.lowPercentile >= 0 && meter.highPercentile <= 1 && meter.highPercentile - meter.lowPercentile >= 0.001f &&
          meter.key >= 0.01f && meter.key <= 1 && meter.centerWeight >= 0 && meter.centerWeight <= 1 &&
          meter.speedUp > 0 && meter.speedUp <= 100 && meter.speedDown > 0 && meter.speedDown <= 100 &&
          delta >= 0 && std::isfinite(delta)))
        throw std::invalid_argument("Invalid metering interval, target, center weighting, adaptation speeds or frame time");
}

glm::vec4 MeterFrame::read(Device& device) const {
    check(vmaInvalidateAllocation(device.allocator, result.allocation, 0, sizeof(glm::vec4)), "Read exposure");
    glm::vec4 value;
    std::memcpy(&value, result.mapped, sizeof(value));
    if (!(value.w > 0 && value.z > 0 && std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z)))
        throw std::runtime_error("Invalid metered camera exposure");
    return value;
}

void MeterFrame::destroy(Device& device) {
    device.destroy(result);
    device.destroy(histogram);
}

void Metering::init(Device& device, PipelineBatch& batch, uint32_t frames) {
    const VkDescriptorSetLayoutBinding inputs[] = {
        {0,sampled,1,compute,nullptr}, {1,storage,1,compute,nullptr},
        {2,storage,1,compute,nullptr}, {3,storage,1,compute,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(inputs));
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &bindings), "Create metering bindings");
    const VkDescriptorPoolSize descriptors[] = {{sampled,frames}, {storage,3*frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = uint32_t(std::size(descriptors));
    create.pPoolSizes = descriptors;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle, &create, nullptr, &pool), "Create exposure descriptor pool");
    VkPushConstantRange range{compute,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(device.handle, &pipeline, nullptr, &layout), "Create metering layout");
    batch.compute(clear,layout,resetMeterCS,"resetMeter");
    batch.compute(histogram,layout,meterCS,"meter");
    batch.compute(adapt,layout,adaptCS,"adapt");
}

void Metering::allocate(Device& device, MeterFrame& frame) const {
    device.localBuffer(frame.histogram, 256 * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    device.buffer(frame.result, sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    check(vkAllocateDescriptorSets(device.handle, &alloc, &frame.set), "Allocate metering descriptors");
}

void Metering::bind(Device& device, const MeterFrame& frame, const Image& source, const MeterFrame& previous) const {
    VkDescriptorImageInfo image{VK_NULL_HANDLE, source.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo buffers[] = {{previous.result.handle,0,VK_WHOLE_SIZE},
        {frame.histogram.handle,0,VK_WHOLE_SIZE}, {frame.result.handle,0,VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t i = 0; i < std::size(writes); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = frame.set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = i ? storage : sampled;
        if (i) w.pBufferInfo = &buffers[i-1];
        else w.pImageInfo = &image;
    }
    vkUpdateDescriptorSets(device.handle, uint32_t(std::size(writes)), writes, 0, nullptr);
}

void Metering::record(VkCommandBuffer cmd, const MeterFrame& frame, uint32_t step, VkExtent2D extent,
                      const View& view, bool resetHistory) const {
    const auto& m = view.meter;
    // Adapt once to the complete exposure. Carry the last image's
    // exposure through intermediate submissions with zero elapsed time.
    const float dt = view.exposure && !view.exposure->last() ? 0.f : view.deltaSeconds;
    const Push push{extent, uint32_t(resetHistory), dt,
                    {view.lighting.ev100, view.lighting.compensation, m.key, m.centerWeight},
                    {m.minEV, m.maxEV, m.lowPercentile, m.highPercentile},
                    m.speedUp, m.speedDown, uint32_t(m.manual)};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &frame.set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, compute, 0, sizeof(push), &push);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step == 0 ? clear : step == 1 ? histogram : adapt);
    if (step == 1) vkCmdDispatch(cmd, (extent.width+31)/32, (extent.height+31)/32, 1);
    else vkCmdDispatch(cmd, 1, 1, 1);
}

void Metering::destroy(Device& device) {
    vkDestroyPipeline(device.handle, clear, nullptr);
    vkDestroyPipeline(device.handle, histogram, nullptr);
    vkDestroyPipeline(device.handle, adapt, nullptr);
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
    vkDestroyDescriptorPool(device.handle, pool, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}
} // namespace cosmic::vk
