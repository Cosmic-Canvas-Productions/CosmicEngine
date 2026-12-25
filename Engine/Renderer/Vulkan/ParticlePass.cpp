#include "ParticlePass.hpp"
#include "FrameGraph.hpp"
#include "Fullscreen.hpp"
#include "PipelineBatch.hpp"
#include "fullscreenVS.h"
#include "particleMotionCS.h"
#include "particleVS.h"
#include "particlePS.h"
#include "particleResolvePS.h"
#include <bit>

namespace cosmic::vk {
namespace {
constexpr auto fragment=VK_SHADER_STAGE_FRAGMENT_BIT, vertex=VK_SHADER_STAGE_VERTEX_BIT, compute=VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto stages=vertex|fragment|compute;
constexpr auto image=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr uint32_t spriteBytes=4*16;
static_assert(sizeof(ParticleFrame::Constants)==128);
} // namespace

void ParticleFrame::destroy(Device& device) {
    device.destroy(emitters);
    device.destroy(sprites);
    *this={};
}

ParticlePass::~ParticlePass() {
    vkDestroyPipeline(device.handle,resolvePipeline,nullptr);
    vkDestroyPipeline(device.handle,drawPipeline,nullptr);
    vkDestroyPipeline(device.handle,simulatePipeline,nullptr);
    vkDestroyPipelineLayout(device.handle,layout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
}

void ParticlePass::init(uint32_t frames) {
    static_assert(sizeof(Input)==12*16 && offsetof(Input,rowX)==9*16);
    const VkDescriptorSetLayoutBinding entries[]={
        {0,storage,1,compute,nullptr},{1,storage,1,compute,nullptr},
        {2,storage,1,vertex,nullptr},{3,image,1,fragment,nullptr},{4,image,1,fragment,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount=uint32_t(std::size(entries));
    info.pBindings=entries;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create particle bindings");
    const VkDescriptorPoolSize descriptors[]={{image,2*frames},{storage,3*frames}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount=2;
    create.pPoolSizes=descriptors;
    create.maxSets=frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create particle descriptor pool");
    std::vector<VkDescriptorSetLayout> layouts(frames,bindings);
    sets.resize(frames);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=pool;
    alloc.descriptorSetCount=frames;
    alloc.pSetLayouts=layouts.data();
    check(vkAllocateDescriptorSets(device.handle,&alloc,sets.data()),"Allocate particle descriptors");
    VkPushConstantRange range{stages,0,sizeof(ParticleFrame::Constants)};
    VkPipelineLayoutCreateInfo setup{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    setup.pushConstantRangeCount=1;
    setup.pPushConstantRanges=&range;
    setup.setLayoutCount=1;
    setup.pSetLayouts=&bindings;
    check(vkCreatePipelineLayout(device.handle,&setup,nullptr,&layout),"Create particle pipeline layout");
    PipelineBatch batch(device);
    batch.compute(simulatePipeline,layout,particleMotionCS,"particleMotion");
    batch.graphics(drawPipeline,layout,device.cameraFormat,{particleVS,particlePS},Raster::Scatter,{},"particleDraw");
    batch.graphics(resolvePipeline,layout,device.cameraFormat,{fullscreenVS,particleResolvePS},Raster::Display,{},"particleResolve");
    batch.finish(1,false);
}

void ParticlePass::validate(std::span<const ParticleSource> sources) {
    ParticleBudget budget;
    for (const auto& source:sources) {
        budget.add(source.emitter);
        for (int i=0;i<4;++i)
            if (!glm::all(glm::lessThanEqual(glm::abs(source.world[i]),glm::vec4(1e12f))) ||
                source.world[i].w!=(i==3 ? 1.f : 0.f))
                throw std::invalid_argument("Invalid particle transform");
    }
}

void ParticlePass::prepare(ParticleFrame& frame,uint32_t slot,const Targets& targets,
                           const View& view,const glm::mat4& projection) {
    inputs.clear();
    frame.count=0;
    uint32_t capacity=0;
    float peak=1;
    const float exposure=std::exp2(view.lighting.compensation-view.lighting.ev100)/1.2f;
    if (!std::isfinite(exposure)) throw std::invalid_argument("Invalid particle exposure");
    for (const auto& source:view.particles) {
        const auto& e=source.emitter;
        capacity+=uint32_t(e.capacity());
        if (!source.visible) continue;
        const auto window=e.active(source.ticks);
        if (!window.count()) continue;
        const auto rows=glm::transpose(source.world);
        inputs.push_back({
            {frame.count,window.burst,uint32_t(window.latest),uint32_t(window.latest>>32)},
            {window.burstAge,window.latestAge,e.rate ? 1.f/e.rate : 0.f,float(ParticleEmitter::hertz)/e.lifetime},
            e.seed,uint32_t(e.additive),e.radius,e.endRadius,
            {e.extent,e.spread},{e.velocity,e.drag},{e.acceleration,0},
            e.color,e.endColor,{e.edge,e.fade,e.stretch,0},rows[0],rows[1],rows[2]
        });
        frame.count+=window.count();
        const auto maxColor=glm::max(e.color,e.endColor);
        peak+=std::max({maxColor.r,maxColor.g,maxColor.b})*exposure*window.count()*(e.additive ? 1.f : 12.f);
    }

    // Grow only a frame whose fence has completed. Keep prior storage if
    // allocation fails, and never write per-sprite data from the CPU.
    auto reserve=[&](Buffer& buffer,uint32_t& previous,uint32_t required,size_t stride,bool local) {
        if (previous>=required) return;
        const auto next=std::bit_ceil(required);
        const auto bytes=VkDeviceSize(next)*stride;
        if (bytes>device.limits.maxStorageBufferRange) throw std::length_error("Particle buffer exceeds GPU range");
        Buffer created;
        if (local) device.localBuffer(created,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        else device.buffer(created,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        device.destroy(buffer);
        buffer=created;
        previous=next;
    };
    reserve(frame.emitters,frame.emitterCapacity,uint32_t(view.particles.size()),sizeof(Input),false);
    reserve(frame.sprites,frame.spriteCapacity,capacity,spriteBytes,true);
    if (!inputs.empty()) check(vmaCopyMemoryToAllocation(device.allocator,inputs.data(),frame.emitters.allocation,
        0,inputs.size()*sizeof(Input)),"Upload particle emitters");

    const auto axis=glm::normalize(view.target-view.eye);
    const auto right=glm::normalize(glm::cross(axis,view.up));
    // Keep headroom for overlapping sprites on 16-bit attachment devices.
    const auto scale=device.cameraFormat==hdrFormat ? std::min(1.f,32768.f/peak) : 1.f;
    frame.camera={projection,{view.eye,0},{right,0},{glm::cross(right,axis),0},
                  uint32_t(inputs.size()),frame.count,exposure,scale};
    frame.set=sets.at(slot);

    const VkDescriptorImageInfo images[]={
        {VK_NULL_HANDLE,targets.cameraSource().view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE,targets.particleLayer.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
    };
    const VkDescriptorBufferInfo buffers[]={
        {frame.emitters.handle,0,VK_WHOLE_SIZE},
        {frame.sprites.handle,0,VK_WHOLE_SIZE},
        {frame.sprites.handle,0,VK_WHOLE_SIZE}
    };
    VkWriteDescriptorSet writes[5]{};
    for (uint32_t i=0;i<5;++i) {
        auto& w=writes[i];
        w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=frame.set;
        w.dstBinding=i;
        w.descriptorCount=1;
        w.descriptorType=i<3 ? storage : image;
        if (i<3) w.pBufferInfo=&buffers[i];
        else w.pImageInfo=&images[i-3];
    }
    vkUpdateDescriptorSets(device.handle,5,writes,0,nullptr);
}

void ParticlePass::bind(VkCommandBuffer cmd,const ParticleFrame& frame,VkPipelineBindPoint point) const {
    vkCmdBindDescriptorSets(cmd,point,layout,0,1,&frame.set,0,nullptr);
    vkCmdPushConstants(cmd,layout,stages,0,sizeof(frame.camera),&frame.camera);
}

void ParticlePass::simulate(VkCommandBuffer cmd,const ParticleFrame& frame) const {
    if (!frame.count) return;
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,simulatePipeline);
    bind(cmd,frame,VK_PIPELINE_BIND_POINT_COMPUTE);
    vkCmdDispatch(cmd,(frame.count+63)/64,1,1);
}

void ParticlePass::draw(VkCommandBuffer cmd,const ParticleFrame& frame,const Targets& targets,VkExtent2D extent) const {
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView=targets.particleLayer.view;
    color.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent=extent;
    rendering.layerCount=1;
    rendering.colorAttachmentCount=1;
    rendering.pColorAttachments=&color;
    vkCmdBeginRendering(cmd,&rendering);
    if (frame.count) {
        VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
        vkCmdSetViewport(cmd,0,1,&viewport);
        vkCmdSetScissor(cmd,0,1,&rendering.renderArea);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,drawPipeline);
        bind(cmd,frame,VK_PIPELINE_BIND_POINT_GRAPHICS);
        vkCmdDraw(cmd,4,frame.count,0,0);
    }
    vkCmdEndRendering(cmd);
}

void ParticlePass::composite(VkCommandBuffer cmd,const ParticleFrame& frame,const Targets& targets,VkExtent2D extent) const {
    bind(cmd,frame,VK_PIPELINE_BIND_POINT_GRAPHICS);
    fullscreen(cmd,extent,targets.particleScene.view,resolvePipeline);
}
} // namespace cosmic::vk
