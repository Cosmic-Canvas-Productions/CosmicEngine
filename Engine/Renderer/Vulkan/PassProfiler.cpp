#include "PassProfiler.hpp"

#include <iostream>

namespace cosmic::vk {

PassProfiler::~PassProfiler() {
    if (pool) vkDestroyQueryPool(gpu, pool, nullptr);
}

// Allocate before acquisition. The pool becomes pending only when
// the submission succeeds, so an abandoned command buffer cannot be read.
void PassProfiler::prepare(Device& device, const rg::Plan& plan) {
    if (!device.timestampBits || ticks.size() >= plan.steps.size()+1) return;
    gpu = device.handle;
    milliseconds = double(device.timestampPeriod) / 1'000'000.0;
    mask = UINT64_MAX >> (64 - device.timestampBits);
    std::vector<uint64_t> next(plan.steps.size()+1);
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = static_cast<uint32_t>(next.size());
    VkQueryPool replacement{};
    check(vkCreateQueryPool(gpu, &info, nullptr, &replacement), "Create pass timestamp pool");
    vkDestroyQueryPool(gpu, pool, nullptr);
    ticks.swap(next);
    pool = replacement;
}

void PassProfiler::begin(VkCommandBuffer cmd, const rg::Plan& plan) {
    if (!pool) return;
    vkCmdResetQueryPool(cmd, pool, 0, static_cast<uint32_t>(plan.steps.size() + 1));
    mark(cmd, 0);
}

void PassProfiler::mark(VkCommandBuffer cmd, size_t index) {
    if (pool)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, static_cast<uint32_t>(index));
}

void PassProfiler::resolve(Device& device, bool print, const TimingCallback& onTimings) {
    if (!pending) return;
    const auto count = static_cast<uint32_t>(pending->steps.size() + 1);
    device.faults.check(vkGetQueryPoolResults(gpu, pool, 0, count, ticks.size() * sizeof(uint64_t), ticks.data(),
                                sizeof(uint64_t), VK_QUERY_RESULT_64_BIT), "Read pass timestamps");
    if (print) std::cout << "GPU intervals (ms)";
    intervals.clear();
    for (size_t i = 0; i < pending->steps.size(); ++i) {
        const auto elapsed = (ticks[i + 1] - ticks[i]) & mask;
        const double ms = double(elapsed) * milliseconds;
        const auto& name = pending->steps[i].name;
        if (print) std::cout << "  " << name << '=' << ms;
        if (onTimings) intervals.push_back({name, ms});
    }
    if (print) std::cout << '\n';
    pending = nullptr;
    if (onTimings) onTimings(intervals);
}

} // namespace cosmic::vk
