#pragma once

#include "Device.hpp"

namespace cosmic::vk {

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
