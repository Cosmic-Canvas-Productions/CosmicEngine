#include "PassProfiler.hpp"
#include "HeapStats.hpp"
#include <Core/FailureJournal.hpp>

#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <syncstream>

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
void PassProfiler::prepare(Device& device, const rg::Plan& plan, bool detail, bool groupedGather) {
    if (!device.timestampBits) return;
    if (detail && groupedGather && !gather) gather=std::make_unique<GatherDetail>(device);
    if (!detail || !groupedGather) gather.reset();
    if (detail && !lighting) lighting=std::make_unique<LightingMarkers>();
    if (!detail) lighting.reset();
    const size_t required=plan.steps.size()+3+(gather ? GatherMarkers::capacity : 0)
        +(lighting ? LightingMarkers::capacity : 0);
    if (ticks.size()>=required) return;
    gpu = device.handle;
    milliseconds = double(device.timestampPeriod) / 1'000'000.0;
    mask = UINT64_MAX >> (64 - device.timestampBits);
    std::vector<uint64_t> next(required);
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
    if (gather) gather->reset();
    if (lighting) lighting->reset();
    lightingBase=canvasBase+2+(gather ? GatherMarkers::capacity : 0);
    vkCmdResetQueryPool(cmd,pool,0,lightingBase+(lighting ? LightingMarkers::capacity : 0));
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

PassProfiler* PassProfiler::startLighting(size_t step) {
    if (!lighting) return nullptr;
    lighting->start(step);
    return this;
}

void PassProfiler::lightingPart(VkCommandBuffer cmd, LightingMarkers::Part part) {
    if (lighting && lighting->enter(part)) mark(cmd,lightingBase+lighting->count-1);
}

bool PassProfiler::startGather(VkCommandBuffer cmd, VkExtent2D raster, VkExtent2D region) {
    if (!gather || !gather->start(raster,region)) return false;
    mark(cmd,canvasBase+2);
    return true;
}

void PassProfiler::finishGatherStage(VkCommandBuffer cmd, std::string_view label) {
    if (!gather || !gather->append(label)) throw std::logic_error("Invalid gather timestamp sequence");
    mark(cmd,canvasBase+2+gather->count-1);
}

void PassProfiler::copyGatherCounters(VkCommandBuffer cmd, VkBuffer work, uint32_t flags) {
    if (!gather || !gather->finish(flags)) throw std::logic_error("Invalid gather counter sequence");
    const VkBufferCopy copy{0,0,gather->words*sizeof(uint32_t)};
    vkCmdCopyBuffer(cmd,work,gather->readback.handle,1,&copy);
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
    if (gather && gather->count>1) {
        // The canvas queries may be unwritten. Read only the contiguous
        // region markers, once the normal submission fence has completed.
        const auto first=canvasBase+2;
        device.faults.check(vkGetQueryPoolResults(gpu,pool,first,gather->count,
            gather->count*sizeof(uint64_t),ticks.data()+first,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT),
            "Read gather timestamps");
        PassClock stages{ticks[first],mask};
        std::osyncstream log(std::clog);
        log << "Gather intervals (ms) submission " << origin.ids.submission
            << " first region 0,0 " << gather->region.width << 'x' << gather->region.height
            << " raster " << gather->raster.width << 'x' << gather->raster.height;
        for (uint32_t i=1;i<gather->count;++i)
            log << "  " << gather->names[i-1] << '=' << double(stages.advance(ticks[first+i]))*milliseconds;
        log << '\n';
        if (gather->words) {
            GatherMarkers::Counters values{};
            const auto bytes=gather->words*sizeof(uint32_t);
            check(vmaInvalidateAllocation(device.allocator,gather->readback.allocation,0,bytes),"Read gather counters");
            std::memcpy(values.data(),gather->readback.mapped,bytes);
            log << "Gather counters submission " << origin.ids.submission
                << " first region 0,0 " << gather->region.width << 'x' << gather->region.height
                << " flags=" << gather->flags << " baseFront=" << values[0] << " baseBack=" << values[1]
                << " layeredFront=" << values[2] << " layeredBack=" << values[3] << " filmRetry=" << values[4];
            if (gather->words==values.size()) log << " baseRetry=" << values[5];
            log << '\n';
        }
    }
    // Neither the optional canvas nor gather queries need to have been
    // written. Read only the lighting boundaries emitted in this slot.
    if (lighting && lighting->count)
        device.faults.check(vkGetQueryPoolResults(gpu,pool,lightingBase,lighting->count,
            lighting->count*sizeof(uint64_t),ticks.data()+lightingBase,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT),
            "Read lighting timestamps");
    if (print) std::cout << "GPU intervals (ms)";
    auto* recorder = trace::current().recorder;
    const bool tracing = recorder && recorder->accepts(origin);
    double totalMs{};
    PassClock clock{ticks[0],mask};
    intervals.clear();
    for (size_t i = 0; i < pending->steps.size(); ++i) {
        const auto start=clock.latest;
        const auto elapsed = clock.advance(ticks[i+1]);
        const double ms = double(elapsed) * milliseconds;
        const auto& name = pending->steps[i].name;
        if (lighting && lighting->active() && lighting->step==i) {
            const auto portions=lighting->split(start,elapsed,mask,{ticks.data()+lightingBase,lighting->count});
            static constexpr std::array labels{"fullscreen","unordered","alpha","transmission","backdrop","pane","other"};
            static_assert(labels.size()==size_t(LightingMarkers::Part::Count));
            std::osyncstream log(std::clog);
            log << "Lighting intervals (ms) submission " << origin.ids.submission
                << " markers=" << lighting->count << " total=" << ms;
            for (size_t part=0;part<labels.size();++part)
                log << "  " << labels[part] << '=' << double(portions[part])*milliseconds;
            log << '\n';
        }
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
