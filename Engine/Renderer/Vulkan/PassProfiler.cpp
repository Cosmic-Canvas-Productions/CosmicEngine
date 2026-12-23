#include "PassProfiler.hpp"
#include "HeapStats.hpp"
#include <Core/FailureJournal.hpp>

#include <cmath>
#include <iostream>

namespace cosmic::vk {

void PassProfiler::sampleMemory(const Device& device, trace::Ticket key, uint64_t frameLeases) {
    auto* recorder = trace::current().recorder;
    if (!recorder || key.session!=recorder->session()) return;
    uint64_t active{}, reserved{}, local{}, budget{};
    visitHeapStats(device,[&](const HeapMemory& heap) {
        active += heap.allocated;
        reserved += heap.reserved;
        if (heap.deviceLocal) { local += heap.usage; budget += heap.budget; }
    });
    recorder->observeMemory(key,{active,reserved,device.allocationLimit,local,budget,frameLeases,
                                 0,0,0,device.reportsBudget()});
    if (!recorder->accepts(key) && !failure::enabled()) return;
    recorder->resolve(key,trace::Kind::Allocation,active);
    recorder->resolve(key,trace::Kind::Reserved,reserved);
    if (device.reportsBudget()) {
        recorder->resolve(key,trace::Kind::DriverLocal,local);
        recorder->resolve(key,trace::Kind::DriverBudget,budget);
    }
    trace::sampleProcess(key);
}

PassProfiler::~PassProfiler() {
    if (pool) vkDestroyQueryPool(gpu, pool, nullptr);
}

// Allocate before acquisition. The pool becomes pending only when
// the submission succeeds, so an abandoned command buffer cannot be read.
void PassProfiler::prepare(Device& device, const rg::Plan& plan) {
    if (!device.timestampBits || ticks.size() >= plan.steps.size()+3) return;
    gpu = device.handle;
    milliseconds = double(device.timestampPeriod) / 1'000'000.0;
    mask = UINT64_MAX >> (64 - device.timestampBits);
    std::vector<uint64_t> next(plan.steps.size()+3);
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
    canvasMeasured=false;
    canvasBase=static_cast<uint32_t>(plan.steps.size()+1);
    vkCmdResetQueryPool(cmd,pool,0,canvasBase+2);
    mark(cmd, 0);
}

void PassProfiler::mark(VkCommandBuffer cmd, size_t index) {
    if (pool)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, static_cast<uint32_t>(index));
}

void PassProfiler::canvasStart(VkCommandBuffer cmd) {
    mark(cmd,canvasBase);
}
void PassProfiler::canvasEnd(VkCommandBuffer cmd) {
    mark(cmd,canvasBase+1);
    canvasMeasured=true;
}

void PassProfiler::resolve(Device& device, bool print, const TimingCallback& onTimings) {
    canvasMs=-1.0;
    if (!pending) return;
    const auto count = static_cast<uint32_t>(pending->steps.size() + (canvasMeasured ? 3 : 1));
    device.faults.check(vkGetQueryPoolResults(gpu, pool, 0, count, ticks.size() * sizeof(uint64_t), ticks.data(),
                                sizeof(uint64_t), VK_QUERY_RESULT_64_BIT), "Read pass timestamps");
    if (canvasMeasured) {
        PassClock canvas{ticks[canvasBase],mask};
        canvasMs = double(canvas.advance(ticks[canvasBase+1])) * milliseconds;
    }
    if (print) std::cout << "GPU intervals (ms)";
    auto* recorder = trace::current().recorder;
    const bool tracing = recorder && recorder->accepts(origin);
    double totalMs{};
    PassClock clock{ticks[0],mask};
    intervals.clear();
    for (size_t i = 0; i < pending->steps.size(); ++i) {
        const auto elapsed = clock.advance(ticks[i+1]);
        const double ms = double(elapsed) * milliseconds;
        const auto& name = pending->steps[i].name;
        if (tracing) {
            totalMs += ms;
            recorder->resolve(origin,trace::Kind::GpuPass,uint64_t(std::llround(ms * 1e6)),name);
        }
        if (print) std::cout << "  " << name << '=' << ms;
        if (onTimings) intervals.push_back({name, ms});
    }
    if (print) std::cout << '\n';
    if (tracing)
        recorder->resolve(origin,trace::Kind::GpuFrame,uint64_t(std::llround(totalMs * 1e6)));
    origin = {};
    pending = nullptr;
    if (onTimings) onTimings(intervals);
}

} // namespace cosmic::vk
