#include "DeformationStream.hpp"
#include "PipelineBatch.hpp"
#include "skinCS.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace cosmic::vk {
namespace {
struct SkinRange {
    uint32_t bindOffset, previousOffset, firstGroup, groups, historyOnly;
    uint32_t stride, normalOffset, initialize;
};
constexpr uint32_t previousSlot = 24;
constexpr uint32_t vectorBytes = 3*sizeof(float);
constexpr size_t maxRuns = 32;
static_assert(sizeof(Vertex) == 40 && offsetof(Vertex,normal) == 12 && previousSlot+12 <= sizeof(Vertex));

// Preserve the CPU palette and quantized influences. Only the GPU copy
// needs dense local joint indices. A section using a contiguous prefix
// already has those indices, even if its skeleton has unused joints.
using WeightWords = std::array<uint32_t,4>;
static_assert(sizeof(WeightWords) == sizeof(SkinWeights));

void compactWeights(std::vector<WeightWords>& gpuWeights, std::span<const SkinWeights> input,
                    const SkinSection& skin, uint32_t count) {
    if (skin.supports.back().joint+1 == skin.supports.size()) return;
    if (gpuWeights.empty()) {
        gpuWeights.resize(input.size());
        std::memcpy(gpuWeights.data(),input.data(),input.size_bytes());
    }
    std::vector<uint32_t> remap(skin.jointCount);
    for (uint32_t slot = 0; slot < skin.supports.size(); ++slot)
        remap[skin.supports[slot].joint] = slot;
    for (uint32_t k = 0; k < count; ++k) {
        const auto i = skin.firstWeight+k;
        auto& words = gpuWeights[i];
        const auto& w = input[i];
        words[0] = words[1] = 0;
        for (unsigned j = 0; j < 4 && w.weight(j); ++j)
            words[j/2] |= remap[w.joint(j)] << (16*(j&1));
    }
}

void appendCopy(std::vector<VkBufferCopy>& list, VkBufferCopy copy) {
    if (!list.empty()) {
        auto& last = list.back();
        if (last.srcOffset+last.size == copy.srcOffset && last.dstOffset+last.size == copy.dstOffset) {
            last.size += copy.size;
            return;
        }
    }
    list.push_back(copy);
}
} // namespace

void DeformationStream::init(const Geometry& geometry) {
    layout = geometry.deformation;
    if (!layout) return;
    layout->validate(geometry.vertices,geometry.indices);
    first = VkDeviceSize(layout->firstVertex()) * sizeof(Vertex);
    rest = geometry.vertices.size_bytes();
    bytes = layout->rest().size_bytes();
}

void DeformationStream::selectSkin(const Device& device, bool allowGpu, const ShaderPair& shaders) {
    if (!layout) return;
    // Choose the physical layout before allocating the shared vertex
    // buffer. Only the GPU kernel writes the compact previous positions.
    jointCount = 0;
    for (const auto& part : layout->sections()) jointCount += uint32_t(part.skin.supports.size());
    const bool packedHistory = shaders.packedPoseHistory;
    const auto tail = !packedHistory ? 2*bytes :
                      shaders.planarPoseHistory ? 3*vectorBytes*layout->rest().size() : bytes;
    gpu = jointCount && allowGpu && device.indirect.compute &&
          rest+tail <= device.maxStorageRange &&
          layout->skinWeights().size_bytes() <= device.maxStorageRange &&
          sizeof(SkinTransform)*jointCount <= device.maxStorageRange;
    packed = gpu && packedHistory;
    planar = packed && shaders.planarPoseHistory;
    if (rest + (gpu ? tail : 2*bytes) > UINT32_MAX)
        throw std::length_error("Deformation history exceeds shader byte addressing");
}

void DeformationStream::initSkin(Device& device, PipelineBatch& batch, uint32_t frames) {
    if (!layout) return;
    sections.resize(layout->sections().size());
    if (!gpu) {
        for (const auto& part : layout->sections()) directCapacity += sizeof(Vertex)*part.vertexCount;
        return;
    }

    std::vector<WeightWords> gpuWeights;
    uint32_t nextJoint = 0;
    std::vector<glm::uvec4> tasks;
    std::vector<std::pair<uint32_t,uint32_t>> spans;
    const auto save = [&](uint32_t start, uint32_t end) {
        for (uint32_t i = start; i < end; i += 64)
            tasks.emplace_back(i,UINT32_MAX,0u,std::min(64u,end-i));
    };
    for (const auto& part : layout->sections()) {
        offsets.push_back({uint32_t(tasks.size()),uint32_t(copies.size())});
        if (packed) spans.emplace_back(part.firstVertex,part.firstVertex+part.vertexCount);
        if (part.skin) {
            const auto& binding = part.skin;
            const auto begin = jointCount == layout->jointCount() ? binding.firstJoint : nextJoint;
            nextJoint += uint32_t(binding.supports.size());
            // Record one transfer per consecutive range. A dense layout
            // keeps original binding order and allows a full-pose memcpy.
            for (uint32_t k = 0; k < binding.supports.size(); ++k) {
                const auto source = binding.firstJoint+binding.supports[k].joint;
                if (k && source == copies.back().first+copies.back().count) ++copies.back().count;
                else copies.push_back({source,begin+k,1});
            }
            compactWeights(gpuWeights,layout->skinWeights(),binding,part.vertexCount);
            for (uint32_t j = 0; j < part.vertexCount; j += 64)
                tasks.emplace_back(part.firstVertex+j,binding.firstWeight+j,begin,
                                   std::min(64u,part.vertexCount-j));
        } else {
            if (packed) save(part.firstVertex,part.firstVertex+part.vertexCount);
            directCapacity += sizeof(Vertex)*part.vertexCount;
        }
    }
    groups = uint32_t(tasks.size());
    offsets.push_back({groups,uint32_t(copies.size())});
    if (packed) {
        // The shader tests an envelope. Initialize the gaps once, on
        // the first pose submission. Rigid vertices never change after
        // that, even if a different scene uses the same geometry.
        uint32_t cursor = layout->firstVertex();
        std::ranges::sort(spans);
        for (auto [start,end] : spans) {
            save(cursor,start);
            cursor = end;
        }
        save(cursor,layout->firstVertex()+uint32_t(layout->rest().size()));
    }
    initialGroups = uint32_t(tasks.size());
    const Device::StaticUpload streams[] = {
        {weights,gpuWeights.empty() ? std::as_bytes(layout->skinWeights()) : std::as_bytes(std::span(gpuWeights)),0},
        {work,std::as_bytes(std::span(tasks)),0}
    };
    device.uploadStatic(streams);
    // Each section can contribute at most one run, plus rigid gaps
    // on the first frame. Smaller layouts never need CPU task data.
    if (sections.size() >= maxRuns) taskList = std::move(tasks);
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
    device.buffer(frame.joints,sizeof(SkinTransform)*jointCount,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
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
    frame.taskBinding = work.handle;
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
    if (planar)
        return {buffer,std::as_bytes(vertices),usage,0,0,false,3*vectorBytes*layout->rest().size()};
    if (layout && !packed) usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    return {buffer,std::as_bytes(vertices),usage,first,bytes,packed};
}

glm::uvec4 DeformationStream::parameters(const PoseFrame& frame, bool sharedMotion) const {
    if (!layout) return {};
    // Until the first pose dispatch the live array is the bind pose.
    if (planar && !historyInitialized && !frame.changed)
        return {layout->firstVertex(),uint32_t(layout->rest().size()),layout->firstVertex(),0};
    const bool moved = frame.changed || sharedMotion;
    const uint32_t history = planar ? (moved ? 4u : 3u) : moved ? (packed ? 2u : 1u) : 0u;
    return {layout->firstVertex(),uint32_t(layout->rest().size()),uint32_t(rest / sizeof(Vertex)),history};
}

void DeformationStream::selectSections(const RenderScene& scene, std::span<const Draw> draws) {
    // All copies of one primitive share a vertex stream. One shown copy
    // is enough, even outside the camera or without a shadow material.
    // These keys cache only the CPU selection, never an upload receipt.
    if (selectionScene == scene.id() && selectionVisibility == scene.visibilityRevision() &&
        selectionTopology == scene.topologyRevision()) return;
    for (auto& section : sections) section.visible = false;
    const auto parts = layout->sections();
    for (const auto& draw : draws) {
        if (draw.hidden) continue;
        if (const auto* part = layout->section(draw.primitiveIndex))
            sections[size_t(part-parts.data())].visible = true;
    }
    selectionScene = scene.id();
    selectionVisibility = scene.visibilityRevision();
    selectionTopology = scene.topologyRevision();
}

void DeformationStream::schedule(Device& device, PoseFrame& frame) {
    // Limit command recording when moving and held actors alternate.
    // The slot fence has retired, so its work binding can safely change.
    const bool full = skinned == layout->skinWeights().size();
    const bool fragmented = runs.size() > maxRuns;
    const bool compact = fragmented && !full && (frame.tasks.handle || !device.allocationLimit);
    if (compact) {
        if (!frame.tasks.handle)
            device.buffer(frame.tasks,taskList.size()*sizeof(glm::uvec4),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        auto* out = static_cast<glm::uvec4*>(frame.tasks.mapped);
        uint32_t next = 0;
        for (const auto& run : runs) {
            for (auto task : std::span(taskList).subspan(run.first,run.count)) {
                if (run.historyOnly) task.y = UINT32_MAX;
                out[next++] = task;
            }
        }
        taskBytes = next*sizeof(glm::uvec4);
        check(vmaFlushAllocation(device.allocator,frame.tasks.allocation,0,taskBytes),"Flush skin work");
        runs.assign(1,Run{0,next,false});
    } else if (full || fragmented) {
        // Keep the original single dispatch under an allocation limit.
        runs.assign(1,Run{0,historyInitialized ? groups : initialGroups,false});
        skinned = uint32_t(layout->skinWeights().size());
    }

    const auto binding = compact ? frame.tasks.handle : work.handle;
    if (binding == frame.taskBinding) return;
    const VkDescriptorBufferInfo tasks{binding,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = frame.set;
    write.dstBinding = 3;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &tasks;
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
    frame.taskBinding = binding;
}

void DeformationStream::prepareSections(Device& device, PoseFrame& frame, const RenderScene& scene) {
    // All cameras share the live and previous positions. Retire motion
    // from the last changed submission once, even after any idle frames.
    // A scene switch replaces all live vertices and leaves the previous
    // stream in the other scene until the next changed submission.
    const bool replace = sceneId && scene.id() != sceneId;
    const auto parts = layout->sections();
    runs.clear();
    remember.clear();
    updates.clear();
    skinned = 0;
    taskBytes = jointBytes = directBytes = 0;
    auto append = [&](uint32_t begin, uint32_t end, bool historyOnly) {
        if (begin == end) return;
        if (!runs.empty() && runs.back().first+runs.back().count == begin &&
            runs.back().historyOnly == historyOnly) runs.back().count += end-begin;
        else runs.push_back({begin,end-begin,historyOnly});
    };
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        const auto stamp = scene.poseRevision(part.primitive);
        auto& state = sections[i];
        const bool changed = replace || stamp != state.uploaded;
        state.write = changed && (replace || state.visible);
        if (!state.write && (!state.visible || !state.retire)) {
            // Parked sections can be shown later, after the live array
            // has changed. Save their bind data before the first write.
            if (planar && !historyInitialized) append(offsets[i].group,offsets[i+1].group,true);
            continue;
        }
        if (skin) append(offsets[i].group,offsets[i+1].group,!changed);
        if (skin && part.skin) {
            if (changed) skinned += part.vertexCount;
        } else {
            const auto offset = sizeof(Vertex)*part.firstVertex, size = sizeof(Vertex)*part.vertexCount;
            if (!packed) appendCopy(remember,{offset,rest+bytes+offset-first,size});
            if (changed) {
                const auto vertices = scene.posedSection(part.primitive);
                auto* out = static_cast<std::byte*>(frame.upload.mapped);
                std::memcpy(out+directBytes,vertices.data(),size);
                appendCopy(updates,{directBytes,offset,size});
                directBytes += size;
            }
        }
    }
    if (!skin) return;
    if (!historyInitialized) append(groups,initialGroups,true);
    schedule(device,frame);
    if (!skinned) return;
    const auto joints = scene.jointTransforms();
    const bool full = skinned == layout->skinWeights().size();
    if (full && jointCount == joints.size()) {
        std::memcpy(frame.joints.mapped,joints.data(),joints.size_bytes());
        jointBytes = joints.size_bytes();
    } else {
        auto* out = static_cast<std::byte*>(frame.joints.mapped);
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!full && !sections[i].write) continue;
            for (uint32_t j = offsets[i].copy; j < offsets[i+1].copy; ++j) {
                const auto& copy = copies[j];
                const auto span = joints.subspan(copy.first,copy.count);
                std::memcpy(out+sizeof(SkinTransform)*copy.slot,span.data(),span.size_bytes());
                jointBytes += span.size_bytes();
            }
        }
    }
    check(vmaFlushAllocation(device.allocator,frame.joints.allocation,0,sizeof(SkinTransform)*jointCount),
          "Flush joint matrices");
}

void DeformationStream::prepare(Device& device, PoseFrame& frame, const RenderScene& scene,
                                std::span<const Draw> draws, const SoftwareWorld& cpu) {
    if (layout.get() != scene.deformation())
        throw std::invalid_argument("Scene and renderer must share the same deformation layout");
    if (!layout) return;
    const bool population = scene.visibilityRevision()!=visibilityRevision ||
                            scene.topologyRevision()!=topologyRevision;
    const bool replace = sceneId && scene.id()!=sceneId;
    // A visible update can advance the overall revision past a parked
    // section. Recheck that section on reveal even without another edit.
    frame.changed = replace || (population && deferred) ||
                    (revision != scene.deformationRevision() &&
                     (sceneId != scene.id() || population || visibleRevision != scene.visibleDeformationRevision()));
    if (!frame.changed) return;
    const auto total = directCapacity + sizeof(HierarchyNode) * cpu.refit.size();
    if (total && !frame.upload.handle) device.buffer(frame.upload,total,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    selectSections(scene,draws);
    prepareSections(device,frame,scene);
    auto written = directBytes;
    regions.clear();
    if (cpu) {
        // Refit in cached RAM. Parent visits repeatedly read both children,
        // which would be expensive on a write-combined staging allocation.
        nodes.resize(cpu.refit.size());
        auto* out = static_cast<std::byte*>(frame.upload.mapped);
        const auto parts = layout->sections();
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!sections[i].write) continue;
            const auto posed = scene.posedSection(parts[i].primitive);
            for (const auto& range : cpu.refit.evaluateSection(i,posed,nodes)) {
                const auto changed = std::span(nodes).subspan(range.first,range.count);
                std::memcpy(out+written,changed.data(),changed.size_bytes());
                appendCopy(regions,{written,range.destination*sizeof(HierarchyNode),changed.size_bytes()});
                written += changed.size_bytes();
            }
        }
    }
    if (written) check(vmaFlushAllocation(device.allocator,frame.upload.allocation,0,written),"Flush deformation staging");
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
    if (skin && !runs.empty()) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skin);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skinLayout,0,1,&frame.set,0,nullptr);
        const auto stride = planar ? vectorBytes : uint32_t(sizeof(Vertex));
        const auto base = uint32_t(rest) - stride*layout->firstVertex();
        const auto normal = planar ? vectorBytes*uint32_t(layout->rest().size()) : vectorBytes;
        const auto previous = planar ? 2*normal : packed ? previousSlot : uint32_t(bytes);
        for (const auto& run : runs) {
            const SkinRange push{base,base+previous,run.first,run.count,uint32_t(run.historyOnly),
                                 stride,normal,uint32_t(planar && !historyInitialized)};
            vkCmdPushConstants(cmd,skinLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
            vkCmdDispatch(cmd,std::min(run.count,1024u),(run.count+1023u)/1024u,1);
        }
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
    if (frame.changed) {
        historyInitialized = true;
        const auto parts = layout->sections();
        deferred = false;
        for (size_t i = 0; i < sections.size(); ++i) {
            auto& state = sections[i];
            const auto stamp = scene.poseRevision(parts[i].primitive);
            if (state.write) state.uploaded = stamp;
            if (state.write || state.visible) state.retire = state.write;
            deferred |= state.uploaded != stamp;
        }
        revision = scene.deformationRevision();
        stats.skinnedVertices = skinned;
        stats.poseVertices = uint32_t(directBytes/sizeof(Vertex))+skinned;
        stats.poseUploadBytes = directBytes+jointBytes+taskBytes;
    }
    sceneId = scene.id();
    visibleRevision = scene.visibleDeformationRevision();
    visibilityRevision = scene.visibilityRevision();
    topologyRevision = scene.topologyRevision();
}

} // namespace cosmic::vk
