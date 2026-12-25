#include "FrameEffect.hpp"
#include "PipelineBatch.hpp"
#include "Fullscreen.hpp"
#include "fullscreenVS.h"
#include "frameProgramPS.h"

namespace cosmic::vk {
namespace {
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
struct Parameters {
    glm::vec2 texel;
    float seconds,delta,nearClip,farClip;
    uint32_t count,history;
};
static_assert(sizeof(Parameters)==32);
} // namespace

FrameEffect::~FrameEffect() {
    vkDestroyPipeline(device.handle,pipeline,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
    device.destroy(code);
}

void FrameEffect::init(PipelineBatch& batch,const FrameProgram& program,uint32_t frames) {
    // At most 2 KiB. An immutable host write avoids stalling a speculative
    // level upload on another device-to-device transfer.
    const auto source=std::as_bytes(program.instructions());
    count=uint32_t(program.instructions().size());
    device.buffer(code,source.size(),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    check(vmaCopyMemoryToAllocation(device.allocator,source.data(),code.allocation,0,source.size()),
          "Upload frame pass");
    const VkDescriptorSetLayoutBinding inputs[]={
        {0,sampled,1,fragment,nullptr}, {1,sampled,1,fragment,nullptr}, {2,storage,1,fragment,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount=3;
    info.pBindings=inputs;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create frame pass bindings");
    const VkDescriptorPoolSize descriptors[]={{sampled,2*frames},{storage,frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount=2;
    create.pPoolSizes=descriptors;
    create.maxSets=frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create frame pass descriptor pool");
    std::vector<VkDescriptorSetLayout> layouts(frames,bindings);
    sets.resize(frames);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=pool;
    alloc.descriptorSetCount=frames;
    alloc.pSetLayouts=layouts.data();
    check(vkAllocateDescriptorSets(device.handle,&alloc,sets.data()),"Allocate frame pass descriptors");
    VkPushConstantRange range{fragment,0,sizeof(Parameters)};
    VkPipelineLayoutCreateInfo setup{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    setup.pushConstantRangeCount=1;
    setup.pPushConstantRanges=&range;
    setup.setLayoutCount=1;
    setup.pSetLayouts=&bindings;
    check(vkCreatePipelineLayout(device.handle,&setup,nullptr,&layout),"Create frame pass layout");
    batch.graphics(pipeline,layout,device.cameraFormat,{fullscreenVS,frameProgramPS},Raster::Display,{},"frameProgram");
}

void FrameEffect::bind(uint32_t slot,VkSampler sampler,VkImageView source,VkImageView previous) const {
    const VkDescriptorImageInfo images[]={
        {sampler,source,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {sampler,previous,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
    };
    VkDescriptorBufferInfo buffer{code.handle,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[3]{};
    for (uint32_t i=0;i<3;++i) {
        auto& w=writes[i];
        w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=sets.at(slot);
        w.dstBinding=i;
        w.descriptorCount=1;
        w.descriptorType=i<2 ? sampled : storage;
        if (i<2) w.pImageInfo=&images[i];
        else w.pBufferInfo=&buffer;
    }
    vkUpdateDescriptorSets(device.handle,3,writes,0,nullptr);
}

void FrameEffect::record(VkCommandBuffer cmd,uint32_t slot,VkImageView output,VkExtent2D extent,
                         const View& view,bool history) const {
    const Parameters push{{1.f/float(extent.width),1.f/float(extent.height)},
                          view.time,view.deltaSeconds,view.nearClip,view.farClip,count,uint32_t(history)};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&sets[slot],0,nullptr);
    vkCmdPushConstants(cmd,layout,fragment,0,sizeof(push),&push);
    fullscreen(cmd,extent,output,pipeline);
}
} // namespace cosmic::vk
