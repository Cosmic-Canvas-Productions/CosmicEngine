#include "Indirect.hpp"
#include "visibilityCS.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace cosmic::vk {
namespace {
using Command = VkDrawIndexedIndirectCommand;
static_assert(sizeof(Command) == 5 * sizeof(uint32_t) && offsetof(Command, firstInstance) == 16);
static_assert(sizeof(VkDrawIndirectCommand)==16 &&
              offsetof(VkDrawIndirectCommand,firstInstance)==offsetof(Command,vertexOffset));
struct CullView {
    visibility::Frustum planes;
    uint32_t totalBatches, firstBatch, compact, packetIds;
};
static_assert(sizeof(CullView) == 112 && offsetof(CullView, totalBatches) == 96);
} // namespace

void IndirectPipeline::init(Device& device, RendererOptions options) {
    mode = visibility::select(options.drawMode, device.indirect);
    packetIds = options.path == RenderPath::Visibility;
    pullRasterUVs = device.pullRasterUVs;
    validate = options.validate;
    profile = options.profile;
    if (mode == visibility::Mode::Direct) {
        std::cout << "Submission: direct" << (options.drawMode == DrawMode::Direct ?
            " (requested)\n" : " (indirect features unavailable)\n");
        return;
    }
    std::cout << "Submission: " << (mode == visibility::Mode::Count ? "indirect count" : "fixed indirect")
              << " | max draws per batch " << std::min(visibility::groupSize, device.indirect.maxDrawCount) << '\n';
    VkDescriptorSetLayoutBinding entries[4]{};
    for (uint32_t i = 0; i < 4; ++i)
        entries[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 4;
    info.pBindings = entries;
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &bindings), "Create visibility bindings");
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullView)};
    VkPipelineLayoutCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    create.setLayoutCount = create.pushConstantRangeCount = 1;
    create.pSetLayouts = &bindings;
    create.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device.handle, &create, nullptr, &layout), "Create visibility layout");
    pipeline = device.computePipeline(layout, visibilityCS);
}

void IndirectPipeline::destroy(Device& device) {
    vkDestroyPipeline(device.handle, pipeline, nullptr);
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
    vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}

bool IndirectPipeline::supports(const Device& device, size_t count) const {
    // At most one group per candidate. The 48-byte input record is larger
    // than either a group or the worst-case output (one count + one draw).
    return pipeline && count && count <= device.maxStorageRange / sizeof(IndirectFrame::Candidate);
}

void IndirectFrame::destroy(Device& device) {
    device.destroy(input);
    device.destroy(ranges);
    device.destroy(commands);
    device.destroy(readback);
    capacity = 0;
    sceneId = 0;
}

void IndirectFrame::reserve(Device& device, const IndirectPipeline& pipeline, size_t count) {
    if (count <= capacity) return;
    const auto next = std::min(device.maxStorageRange / sizeof(Candidate), std::bit_ceil(count));
    // Keep the entire old batch usable if any allocation fails.
    IndirectFrame replacement;
    try {
        device.buffer(replacement.input, next * sizeof(Candidate), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        device.buffer(replacement.ranges, next * sizeof(visibility::Batch), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        const auto bytes = next * (sizeof(Command) + sizeof(uint32_t));
        VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
        if (pipeline.inspect()) {
            usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            device.buffer(replacement.readback, pipeline.validate ? bytes : next * sizeof(uint32_t),
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        }
        device.localBuffer(replacement.commands, bytes, usage);
    } catch (...) {
        replacement.destroy(device);
        throw;
    }
    destroy(device);
    input = replacement.input;
    ranges = replacement.ranges;
    readback = replacement.readback;
    commands = replacement.commands;
    capacity = next;
}

void IndirectFrame::bind(Device& device, VkBuffer instances) {
    const VkDescriptorBufferInfo buffers[] = {
        {instances, 0, VK_WHOLE_SIZE}, {input.handle, 0, VK_WHOLE_SIZE},
        {ranges.handle, 0, VK_WHOLE_SIZE}, {commands.handle, 0, VK_WHOLE_SIZE}
    };
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(device.handle, 4, writes, 0, nullptr);
}

VkDeviceSize IndirectFrame::offset(size_t first) const {
    return groups.size() * sizeof(uint32_t) + first * sizeof(Command);
}

void IndirectFrame::prepare(Device& device, const IndirectPipeline& pipeline, const RenderScene& scene,
                            std::span<const Draw> draws, VkBuffer instances, const glm::mat4& camera) {
    planes = visibility::extract(camera);
    compact = pipeline.mode == visibility::Mode::Count;
    const auto records = scene.records();
    if (scene.id() != sceneId || scene.topologyRevision() != revision) {
        reserve(device, pipeline, draws.size());
        sceneId = 0;
        groups = visibility::batches(draws, device.indirect.maxDrawCount, pipeline.packetIds);
        candidates.clear();
        deformable.clear();
        candidates.reserve(draws.size());
        for (const auto& draw : draws) {
            if (scene.deformation() && scene.deformation()->section(draw.primitiveIndex))
                deformable.push_back(uint32_t(candidates.size()));
            const auto& box = scene.primitive(draw.primitiveIndex).bounds;
            const auto generation = records[draw.instanceSlot].identity.y;
            candidates.push_back({{box.lower, 0}, {box.upper, 0},
                {draw.mesh.indexCount, draw.mesh.firstIndex, draw.instanceSlot, generation}});
        }
        check(vmaCopyMemoryToAllocation(device.allocator, candidates.data(), input.allocation, 0,
                                       candidates.size() * sizeof(Candidate)), "Upload visibility inputs");
        check(vmaCopyMemoryToAllocation(device.allocator, groups.data(), ranges.allocation, 0,
                                       groups.size() * sizeof(visibility::Batch)), "Upload visibility batches");
        bind(device, instances);
        copyBytes = offset(pipeline.validate ? draws.size() : 0);
        sceneId = scene.id();
        revision = scene.topologyRevision();
        deformation = scene.deformationRevision();
    } else if (scene.deformationRevision() != deformation) {
        // An offscreen bind pose may move into view. Patch all affected
        // packets, including every instance of the same primitive. Coalesce
        // consecutive uploads without reordering IDs or rewriting batches.
        size_t first = 0, end = 0;
        auto upload = [&] {
            if (first == end) return;
            check(vmaCopyMemoryToAllocation(device.allocator, candidates.data()+first, input.allocation,
                                           first*sizeof(Candidate), (end-first)*sizeof(Candidate)),
                  "Update deformed visibility bounds");
        };
        for (const auto i : deformable) {
            const auto primitive = draws[i].primitiveIndex;
            if (scene.poseRevision(primitive) <= deformation) continue;
            const auto& box = scene.primitive(primitive).bounds;
            candidates[i].lower = {box.lower,0};
            candidates[i].upper = {box.upper,0};
            if (i != end) {
                upload();
                first = i;
            }
            end = size_t(i)+1;
        }
        upload();
        deformation = scene.deformationRevision();
    }
    if (pipeline.validate) {
        expected.clear();
        expected.reserve(draws.size());
        // Use the live scene as the oracle. Reading the candidate cache
        // here would validate a stale bound against itself.
        for (const auto& draw : draws) {
            const auto& instance = records[draw.instanceSlot];
            if (instance.visible()==draw.hidden)
                throw std::runtime_error("Draw visibility disagrees with live instance");
            expected.push_back(instance.visible() && visibility::visible(planes, instance.world,
                                                                         scene.primitive(draw.primitiveIndex).bounds));
        }
    }
}

void IndirectFrame::dispatch(VkCommandBuffer cmd, const IndirectPipeline& pipeline, uint32_t maxGroups) const {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.layout, 0, 1, &set, 0, nullptr);
    CullView params{planes, static_cast<uint32_t>(groups.size()), 0, uint32_t(compact),
                    uint32_t(pipeline.packetIds) | (uint32_t(pipeline.pullRasterUVs)<<1)};
    while (params.firstBatch < params.totalBatches) {
        const auto count = std::min(maxGroups, params.totalBatches - params.firstBatch);
        vkCmdPushConstants(cmd, pipeline.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
        vkCmdDispatch(cmd, count, 1, 1);
        params.firstBatch += count;
    }
}

void IndirectFrame::draw(VkCommandBuffer cmd, size_t group,bool pull) const {
    const auto& batch = groups[group];
    if (pull && compact)
        vkCmdDrawIndirectCount(cmd,commands.handle,offset(batch.first),commands.handle,
                               group*sizeof(uint32_t),batch.count,sizeof(Command));
    else if (pull)
        vkCmdDrawIndirect(cmd,commands.handle,offset(batch.first),batch.count,sizeof(Command));
    else if (compact)
        vkCmdDrawIndexedIndirectCount(cmd, commands.handle, offset(batch.first), commands.handle,
                                      group * sizeof(uint32_t), batch.count, sizeof(Command));
    else
        vkCmdDrawIndexedIndirect(cmd, commands.handle, offset(batch.first), batch.count, sizeof(Command));
}

void IndirectFrame::copyResults(VkCommandBuffer cmd) const {
    const VkBufferCopy copy{0, 0, copyBytes};
    vkCmdCopyBuffer(cmd, commands.handle, readback.handle, 1, &copy);
}

void IndirectFrame::resolve(Device& device, const IndirectPipeline& pipeline) {
    if (!pending) return;
    pending = false;
    check(vmaInvalidateAllocation(device.allocator, readback.allocation, 0, copyBytes), "Read visibility results");
    const auto* bytes = static_cast<const std::byte*>(readback.mapped);
    size_t visible = 0;
    for (size_t i = 0; i < groups.size(); ++i) {
        const auto& group = groups[i];
        uint32_t count;
        std::memcpy(&count, bytes + i * sizeof(count), sizeof(count));
        if (count > group.count) throw std::runtime_error("Indirect batch exceeded allocated range");
        visible += count;
        if (!pipeline.validate) continue;
        uint32_t kept = 0;
        for (uint32_t j = 0; j < group.count; ++j) {
            const auto source = group.first + j;
            const bool keep = expected[source] != 0;
            if (compact && !keep) continue;
            const auto dest = group.first + (compact ? kept : j);
            if (compact && kept >= count) throw std::runtime_error("Missing visible indirect draw");
            Command actual;
            std::memcpy(&actual, bytes + offset(dest), sizeof(actual));
            const auto& packet = candidates[source].draw;
            const bool packetIds=pipeline.packetIds && !group.blended;
            const auto firstInstance=packetIds ? source : packet.z;
            const auto fourth=pipeline.pullRasterUVs ? firstInstance : 0u;
            if (actual.indexCount != packet.x || actual.firstIndex != packet.y ||
                actual.firstInstance != firstInstance || uint32_t(actual.vertexOffset)!=fourth || actual.instanceCount != uint32_t(keep))
                throw std::runtime_error("GPU visibility disagrees with CPU reference at packet " + std::to_string(source));
            kept += keep;
        }
        if (kept != count) throw std::runtime_error("Incorrect GPU draw count in batch " + std::to_string(i));
    }
    if (pipeline.profile)
        std::cout << "GPU visibility: " << visible << "/" << candidates.size() << " primitives in "
                  << groups.size() << " indirect calls" << (pipeline.validate ? " (verified)" : "") << '\n';
}

} // namespace cosmic::vk
