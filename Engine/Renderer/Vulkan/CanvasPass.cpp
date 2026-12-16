#include "CanvasPass.hpp"
#include "canvasVS.h"
#include "canvasPS.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace cosmic::vk {
namespace {
struct Screen {
    float x,y;
    uint32_t manualGamma,unused;
};
static_assert(sizeof(Screen)==16);

uint32_t capacity(const Device& device,uint32_t size) {
    if (size>device.limits.maxStorageBufferRange) throw std::length_error("Canvas storage exceeds the device limit");
    return std::min(device.limits.maxStorageBufferRange,std::bit_ceil(std::max(size,256u)));
}
} // namespace

void CanvasFrame::destroy(Device& device) noexcept {
    if (pool) vkDestroyDescriptorPool(device.handle,pool,nullptr);
    device.destroy(quads);
    device.destroy(masks);
    pool={};
    set={};
    quadBytes=maskBytes=count=0;
    uploaded.clear();
}

void CanvasPass::destroy(Device& device) noexcept {
    if (pipeline) vkDestroyPipeline(device.handle,pipeline,nullptr);
    if (layout) vkDestroyPipelineLayout(device.handle,layout,nullptr);
    if (inputs) vkDestroyDescriptorSetLayout(device.handle,inputs,nullptr);
    *this={};
}

void CanvasPass::ensurePipeline(Device& device,VkFormat output) {
    if (pipeline && format==output) return;
    if (!inputs) {
        const VkDescriptorSetLayoutBinding bindings[]={
            {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}
        };
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount=2;
        info.pBindings=bindings;
        VkDescriptorSetLayout created{};
        check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&created),"Create canvas bindings");
        inputs=created;
    }
    if (!layout) {
        const VkPushConstantRange constants{VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(Screen)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount=1;
        info.pSetLayouts=&inputs;
        info.pushConstantRangeCount=1;
        info.pPushConstantRanges=&constants;
        VkPipelineLayout created{};
        check(vkCreatePipelineLayout(device.handle,&info,nullptr,&created),"Create canvas layout");
        layout=created;
    }
    auto created=device.pipeline(layout,output,{canvasVS,canvasPS},Raster::Canvas);
    // Format changes already require the display pass to drain all frames.
    if (pipeline) vkDestroyPipeline(device.handle,pipeline,nullptr);
    pipeline=created;
    format=output;
}

void CanvasPass::ensureBuffers(Device& device,CanvasFrame& f,uint32_t quads,uint32_t masks) {
    if (f.set && quads<=f.quadBytes && masks<=f.maskBytes) return;
    auto quadSize=capacity(device,quads);
    auto maskSize=capacity(device,masks);
    if (!f.set) {
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets=1;
        pool.poolSizeCount=1;
        pool.pPoolSizes=&size;
        VkDescriptorPool created{};
        check(vkCreateDescriptorPool(device.handle,&pool,nullptr,&created),"Create canvas descriptor pool");
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=created;
        alloc.descriptorSetCount=1;
        alloc.pSetLayouts=&inputs;
        VkDescriptorSet result{};
        auto code=vkAllocateDescriptorSets(device.handle,&alloc,&result);
        if (code!=VK_SUCCESS) {
            vkDestroyDescriptorPool(device.handle,created,nullptr);
            check(code,"Allocate canvas descriptor set");
        }
        f.pool=created;
        f.set=result;
    }

    // Only the completed frame slot can grow. Preserve both old buffers
    // and their descriptors if either new allocation fails.
    Buffer newQuads{},newMasks{};
    try {
        if (quadSize>f.quadBytes) device.buffer(newQuads,quadSize,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        if (maskSize>f.maskBytes) device.buffer(newMasks,maskSize,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    } catch (...) {
        device.destroy(newQuads);
        device.destroy(newMasks);
        throw;
    }
    if (newQuads.handle) {
        device.destroy(f.quads);
        f.quads=newQuads;
        f.quadBytes=quadSize;
    }
    if (newMasks.handle) {
        device.destroy(f.masks);
        f.masks=newMasks;
        f.maskBytes=maskSize;
        f.uploaded.clear();
    }
    const VkDescriptorBufferInfo buffers[]={{f.quads.handle,0,f.quadBytes},{f.masks.handle,0,f.maskBytes}};
    VkWriteDescriptorSet writes[2]{};
    for (uint32_t i=0;i<2;++i) {
        writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet=f.set;
        writes[i].dstBinding=i;
        writes[i].descriptorCount=1;
        writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo=buffers+i;
    }
    vkUpdateDescriptorSets(device.handle,2,writes,0,nullptr);
}

void CanvasPass::prepare(Device& device,CanvasFrame& f,VkExtent2D extent,VkFormat output,
                         const ui::Presentation& view) {
    auto& batch=view.canvas.prepare(extent.width,extent.height,view.design,view.commands,view.text);
    f.count=0;
    if (view.transfer) *view.transfer={};
    if (batch.quads().empty()) return;
    ensurePipeline(device,output);
    auto bytes=uint32_t(batch.quads().size_bytes());
    ensureBuffers(device,f,bytes,batch.maskBytes());
    std::memcpy(f.quads.mapped,batch.quads().data(),bytes);
    check(vmaFlushAllocation(device.allocator,f.quads.allocation,0,bytes),"Flush canvas draws");

    uint32_t first=batch.maskBytes(),last=0,copied=0;
    f.uploaded.resize(batch.masks().size());
    uint32_t offset=0;
    size_t index=0;
    for (auto mask:batch.masks()) {
        auto& dst=f.uploaded[index++];
        auto size=uint32_t(mask.bytes.size());
        if (dst.token!=mask.token || dst.offset!=offset) {
            std::memcpy(static_cast<uint8_t*>(f.masks.mapped)+offset,mask.bytes.data(),size);
            dst={mask.token,offset};
            first=std::min(first,offset);
            last=offset+size;
            copied+=size;
        }
        offset+=size;
    }
    if (last>first) {
        auto result=vmaFlushAllocation(device.allocator,f.masks.allocation,first,last-first);
        if (result!=VK_SUCCESS) {
            f.uploaded.clear();
            check(result,"Flush canvas coverage");
        }
    }
    f.count=uint32_t(batch.quads().size());
    if (view.transfer) *view.transfer={f.count,bytes,copied,f.quadBytes,f.maskBytes};
}

void CanvasPass::record(VkCommandBuffer cmd,const CanvasFrame& f,VkExtent2D extent,bool manualGamma) const {
    const VkViewport full{0,0,float(extent.width),float(extent.height),0,1};
    const VkRect2D rect{{0,0},extent};
    const Screen screen{1.f/extent.width,1.f/extent.height,uint32_t(manualGamma),0};
    vkCmdSetViewport(cmd,0,1,&full);
    vkCmdSetScissor(cmd,0,1,&rect);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&f.set,0,nullptr);
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(screen),&screen);
    vkCmdDraw(cmd,6,f.count,0,0);
}

} // namespace cosmic::vk
