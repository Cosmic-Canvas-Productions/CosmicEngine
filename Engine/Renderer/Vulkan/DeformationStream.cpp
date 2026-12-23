#include "DeformationStream.hpp"
#include "PipelineBatch.hpp"
#include "skinCS.h"

#include <algorithm>

#include <cstring>
#include <stdexcept>
#include <utility>

namespace cosmic::vk {
namespace {
struct SkinRange {
    uint32_t bindOffset, previousOffset, groups;
};
constexpr uint32_t previousSlot = 24;
static_assert(sizeof(Vertex) == 40 && offsetof(Vertex,normal) == 12 && previousSlot+12 <= sizeof(Vertex));
} // namespace

void DeformationStream::init(const Geometry& geometry) {
    layout = geometry.deformation;
    if (!layout) return;
    layout->validate(geometry.vertices,geometry.indices);
    first = VkDeviceSize(layout->firstVertex()) * sizeof(Vertex);
    rest = geometry.vertices.size_bytes();
    bytes = layout->rest().size_bytes();
}

void DeformationStream::selectSkin(const Device& device, bool allowGpu, bool packedHistory) {
    if (!layout) return;
    // Choose the physical layout before allocating the shared vertex
    // buffer. Only the GPU kernel writes the compact previous positions.
    gpu = layout->jointCount() && allowGpu && device.indirect.compute &&
          rest+(packedHistory ? 1 : 2)*bytes <= device.maxStorageRange &&
          layout->skinWeights().size_bytes() <= device.maxStorageRange &&
          sizeof(SkinTransform)*layout->jointCount() <= device.maxStorageRange;
    packed = gpu && packedHistory;
    if (rest + (packed ? 1 : 2)*bytes > UINT32_MAX)
        throw std::length_error("Deformation history exceeds shader byte addressing");
}

void DeformationStream::initSkin(Device& device, PipelineBatch& batch, uint32_t frames) {
    if (!layout) return;
    if (!gpu) {
        directBytes = bytes;
        remember.push_back({first,rest+bytes,bytes});
        updates.push_back({0,first,bytes});
        return;
    }

    std::vector<glm::uvec4> tasks;
    std::vector<std::pair<uint32_t,uint32_t>> sections;
    const auto save = [&](uint32_t start, uint32_t end) {
        for (uint32_t i = start; i < end; i += 64)
            tasks.emplace_back(i,UINT32_MAX,0u,std::min(64u,end-i));
    };
    for (const auto& part : layout->sections()) {
        if (packed) sections.emplace_back(part.firstVertex,part.firstVertex+part.vertexCount);
        if (part.skin) {
            for (uint32_t j = 0; j < part.vertexCount; j += 64)
                tasks.emplace_back(part.firstVertex+j,part.skin.firstWeight+j,part.skin.firstJoint,
                                   std::min(64u,part.vertexCount-j));
        } else {
            const auto offset = sizeof(Vertex)*part.firstVertex, size = sizeof(Vertex)*part.vertexCount;
            direct.push_back(part.primitive);
            if (packed) save(part.firstVertex,part.firstVertex+part.vertexCount);
            else remember.push_back({offset,rest+bytes+offset-first,size});
            updates.push_back({directBytes,offset,size});
            directBytes += size;
        }
    }
    groups = uint32_t(tasks.size());
    if (packed) {
        // The shader tests an envelope. Initialize the gaps once, on
        // the first pose submission. Rigid vertices never change after
        // that, even if a different scene uses the same geometry.
        uint32_t cursor = layout->firstVertex();
        std::ranges::sort(sections);
        for (auto [start,end] : sections) {
            save(cursor,start);
            cursor = end;
        }
        save(cursor,layout->firstVertex()+uint32_t(layout->rest().size()));
    }
    initialGroups = uint32_t(tasks.size());
    const Device::StaticUpload streams[] = {
        {weights,std::as_bytes(layout->skinWeights()),0}, {work,std::as_bytes(std::span(tasks)),0}
    };
    device.uploadStatic(streams);
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    const VkDescriptorSetLayoutBinding inputs[] = {
        {0,storage,1,compute,nullptr}, {1,storage,1,compute,nullptr},
        {2,storage,1,compute,nullptr}, {3,storage,1,compute,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(inputs));
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create skin bindings");
    const VkDescriptorPoolSize descriptors{storage,4*frames};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = 1;
    create.pPoolSizes = &descriptors;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create skin descriptor pool");
    VkPushConstantRange range{compute,0,sizeof(SkinRange)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(device.handle,&pipeline,nullptr,&skinLayout),"Create skin pipeline layout");
    batch.compute(skin,skinLayout,skinCS,"skin");
}

void DeformationStream::initFrame(Device& device, PoseFrame& frame, VkBuffer vertices) const {
    if (!skin) return;
    device.buffer(frame.joints,sizeof(SkinTransform)*layout->jointCount(),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    check(vkAllocateDescriptorSets(device.handle,&alloc,&frame.set),"Allocate skin descriptors");
    const VkDescriptorBufferInfo buffers[] = {{vertices,0,VK_WHOLE_SIZE},{weights.handle,0,VK_WHOLE_SIZE},
        {frame.joints.handle,0,VK_WHOLE_SIZE},{work.handle,0,VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t i = 0; i < std::size(writes); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = frame.set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(writes)),writes,0,nullptr);
}

void DeformationStream::destroy(Device& device) {
    vkDestroyPipeline(device.handle,skin,nullptr);
    vkDestroyPipelineLayout(device.handle,skinLayout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
    device.destroy(weights);
    device.destroy(work);
}

Device::StaticUpload DeformationStream::stream(Buffer& buffer, std::span<const Vertex> vertices,
                                                VkBufferUsageFlags usage) const {
    if (layout && !packed) usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    return {buffer,std::as_bytes(vertices),usage,first,bytes,packed};
}

glm::uvec4 DeformationStream::parameters(const PoseFrame& frame, bool sharedMotion) const {
    if (!layout) return {};
    const uint32_t history = frame.changed || sharedMotion ? (packed ? 2u : 1u) : 0u;
    return {layout->firstVertex(),uint32_t(layout->rest().size()),uint32_t(rest / sizeof(Vertex)),history};
}

void DeformationStream::prepare(Device& device, PoseFrame& frame, const RenderScene& scene, const SoftwareWorld& cpu) {
    if (layout.get() != scene.deformation())
        throw std::invalid_argument("Scene and renderer must share the same deformation layout");
    frame.changed = layout && (revision != scene.deformationRevision() || (sceneId && sceneId != scene.id()));
    if (!frame.changed) return;
    const auto total = directBytes + sizeof(HierarchyNode) * cpu.refit.size();
    if (total && !frame.upload.handle) device.buffer(frame.upload,total,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    auto* out = static_cast<std::byte*>(frame.upload.mapped);
    if (skin) {
        const auto joints = scene.jointTransforms();
        std::memcpy(frame.joints.mapped,joints.data(),joints.size_bytes());
        check(vmaFlushAllocation(device.allocator,frame.joints.allocation,0,joints.size_bytes()),"Flush joint matrices");
        for (size_t i = 0; i < direct.size(); ++i) {
            const auto part = scene.directPose(direct[i]);
            std::memcpy(out+updates[i].srcOffset,part.data(),part.size_bytes());
        }
    } else {
        const auto posed = scene.posedVertices();
        std::memcpy(out,posed.data(),bytes);
        if (cpu) {
            if (regions.empty()) {
                for (const auto& r : cpu.refit.ranges())
                    regions.push_back({bytes + r.first*sizeof(HierarchyNode),r.destination*sizeof(HierarchyNode),
                                       r.count*sizeof(HierarchyNode)});
                nodes.resize(cpu.refit.size());
            }
            // Refit in cached RAM. Parent visits repeatedly read both children,
            // which would be expensive on a write-combined staging allocation.
            cpu.refit.evaluate(posed,nodes);
            std::memcpy(out+bytes,nodes.data(),total-bytes);
        }
    }
    if (total) check(vmaFlushAllocation(device.allocator,frame.upload.allocation,0,total),"Flush deformation staging");
}

void DeformationStream::record(VkCommandBuffer cmd, const PoseFrame& frame, VkBuffer vertices, const SoftwareWorld& cpu) const {
    if (!frame.changed) return;
    auto barrier = [&](VkPipelineStageFlags2 from, VkAccessFlags2 source, VkPipelineStageFlags2 to, VkAccessFlags2 destination) {
        VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        memory.srcStageMask = from;
        memory.srcAccessMask = source;
        memory.dstStageMask = to;
        memory.dstAccessMask = destination;
        VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.memoryBarrierCount = 1;
        info.pMemoryBarriers = &memory;
        vkCmdPipelineBarrier2(cmd,&info);
    };
    constexpr auto all = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, copy = VK_PIPELINE_STAGE_2_COPY_BIT;
    constexpr auto read = VK_ACCESS_2_TRANSFER_READ_BIT, write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    // Drain every reader of the shared geometry, including the last
    // frame's ray queries. Never use a hardware-only stage on software.
    constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr auto access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    auto stages = skin ? copy | compute : copy;
    barrier(all,VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,stages,read | write | (skin ? access : 0));
    if (skin) {
        const auto count = historyInitialized ? groups : initialGroups;
        const SkinRange push{uint32_t(rest-first),uint32_t(rest-first+(packed ? previousSlot : bytes)),count};
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skin);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skinLayout,0,1,&frame.set,0,nullptr);
        vkCmdPushConstants(cmd,skinLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
        vkCmdDispatch(cmd,std::min(count,1024u),(count+1023u)/1024u,1);
        if (!updates.empty()) barrier(compute,access,copy,read | write);
    }
    if (!remember.empty()) {
        vkCmdCopyBuffer(cmd,vertices,vertices,uint32_t(remember.size()),remember.data());
        if (!regions.empty())
            vkCmdCopyBuffer(cmd,frame.upload.handle,cpu.geometry.handle,uint32_t(regions.size()),regions.data());
        barrier(copy,read,copy,write);
    }
    if (!updates.empty())
        vkCmdCopyBuffer(cmd,frame.upload.handle,vertices,uint32_t(updates.size()),updates.data());
    barrier(stages,write | (skin ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0),all,VK_ACCESS_2_MEMORY_READ_BIT);
}

void DeformationStream::submitted(const PoseFrame& frame, const RenderScene& scene, SceneStats& stats) {
    if (!layout) return;
    sceneId = scene.id();
    revision = scene.deformationRevision();
    if (frame.changed) {
        historyInitialized = true;
        stats.skinnedVertices = skin ? uint32_t(layout->skinWeights().size()) : 0;
        stats.poseVertices = uint32_t(directBytes/sizeof(Vertex))+stats.skinnedVertices;
        stats.poseUploadBytes = directBytes+(skin ? scene.jointTransforms().size_bytes() : 0);
    }
}

} // namespace cosmic::vk
