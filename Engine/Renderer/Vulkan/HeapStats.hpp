#pragma once

#include "Device.hpp"
#include <Core/Telemetry.hpp>

namespace cosmic::vk {

// Report the actual allocation of each new resource, including any padding
// required by the device. These values are already part of allocatorActive.
inline void traceBuffer(const Device& device, const Buffer& buffer, std::string_view label) {
    if (const auto key = trace::ticket()) {
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(device.allocator,buffer.allocation,&info);
        trace::current().recorder->resolve(key,trace::Kind::ResourceBytes,info.size,label);
    }
}

inline void visitHeapStats(const Device& device, auto visit) {
    // Keep driver telemetry on demand. VMA's allocation policy is unchanged.
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    if (device.reportsBudget()) props.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(device.gpu, &props);
    VmaBudget totals[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(device.allocator, totals);
    for (uint32_t i = 0; i < props.memoryProperties.memoryHeapCount; ++i) {
        const auto& heap = props.memoryProperties.memoryHeaps[i];
        const auto& stats = totals[i].statistics;
        visit(HeapMemory{heap.size, stats.allocationBytes, stats.blockBytes,
            stats.allocationCount, stats.blockCount, bool(heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT),
            budget.heapUsage[i], budget.heapBudget[i]});
    }
}

} // namespace cosmic::vk
