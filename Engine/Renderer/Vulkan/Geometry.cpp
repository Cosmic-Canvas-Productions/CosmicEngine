#include "Device.hpp"
#include "GeometryUpload.hpp"

#include <cstring>
#include <stdexcept>

namespace cosmic::vk {

Device::StaticTransfer::~StaticTransfer() {
    if (!owner) return;
    // The renderer normally drains the queue before destroying the
    // candidate. Keep the staging memory safe on early exit too.
    if (submitted && !owner->faults.lost())
        vkWaitForFences(owner->handle,1,&done,VK_TRUE,UINT64_MAX);
    vkDestroyFence(owner->handle,done,nullptr);
    vkDestroyCommandPool(owner->handle,pool,nullptr);
    owner->destroy(staging);
}

VkCommandBuffer Device::beginTransfer(StaticTransfer& batch) {
    if (batch.owner) throw std::logic_error("Static transfer already in flight");
    batch.owner=this;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = family;
    check(vkCreateCommandPool(handle, &pool, nullptr, &batch.pool), "Create transfer pool");
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = batch.pool;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd{};
    check(vkAllocateCommandBuffers(handle, &alloc, &cmd), "Allocate transfer command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "Begin transfer");
    return cmd;
}

void Device::submitTransfer(StaticTransfer& batch, VkCommandBuffer cmd, bool wait) {
    check(vkEndCommandBuffer(cmd), "End transfer");

    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(handle, &fence, nullptr, &batch.done), "Create transfer fence");
    VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    command.commandBuffer = cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
    faults.check(vkQueueSubmit2(queue, 1, &submit, batch.done), "Submit transfer");
    batch.submitted=true;
    if (wait) {
        faults.check(vkWaitForFences(handle, 1, &batch.done, VK_TRUE, UINT64_MAX), "Wait for transfer");
        batch.submitted=false;
    }
}

// Publish the transfer writes to the host before waiting on the fence.
// The caller invalidates the appropriate allocation before reading.
void Device::submitReadback(StaticTransfer& batch, VkCommandBuffer cmd) {
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &host;
    vkCmdPipelineBarrier2(cmd,&dependency);
    submitTransfer(batch,cmd,true);
}

// Static streams go through one staging allocation and one startup submission.
void Device::uploadStatic(std::span<const StaticUpload> streams, StaticTransfer* pending) {
    StaticTransfer immediate;
    auto& batch=pending ? *pending : immediate;
    const auto cmd=beginTransfer(batch);
    constexpr auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    size_t size = 0;
    for (const auto& stream : streams) {
        const auto extra = stream.tailBytes * (stream.singleTail ? 1 : 2);
        localBuffer(stream.buffer, stream.bytes.size() + extra + stream.reserve, stream.usage | usage);
        size += stream.bytes.size();
    }

    buffer(batch.staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    auto* mapped = static_cast<std::byte*>(batch.staging.mapped);
    for (const auto& stream : streams) {
        std::memcpy(mapped, stream.bytes.data(), stream.bytes.size());
        mapped += stream.bytes.size();
    }
    check(vmaFlushAllocation(allocator, batch.staging.allocation, 0, VK_WHOLE_SIZE), "Flush static staging");

    VkDeviceSize offset = 0;
    for (const auto& stream : streams) {
        const VkBufferCopy copies[] = {
            {offset,0,stream.bytes.size()},
            {offset + stream.tailOffset,stream.bytes.size(),stream.tailBytes},
            {offset + stream.tailOffset,stream.bytes.size() + stream.tailBytes,stream.tailBytes}
        };
        const uint32_t count = !stream.tailBytes ? 1 : stream.singleTail ? 2 : 3;
        vkCmdCopyBuffer(cmd, batch.staging.handle, stream.buffer.handle, count, copies);
        offset += stream.bytes.size();
    }
    publishStatic(*this,cmd);
    submitTransfer(batch,cmd,!pending);
}

void publishStatic(const Device& device,VkCommandBuffer cmd) {
    VkMemoryBarrier2 visibility{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    visibility.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    visibility.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    visibility.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    visibility.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                               VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    if (device.indirect.compute) visibility.dstStageMask |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (device.rays) {
        visibility.dstStageMask |= VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        visibility.dstAccessMask |= VK_ACCESS_2_SHADER_READ_BIT;
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &visibility;
    vkCmdPipelineBarrier2(cmd, &dependency);
}
} // namespace cosmic::vk
