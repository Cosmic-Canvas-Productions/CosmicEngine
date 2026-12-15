#include "SoakRun.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <locale>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {
struct HostMemory {
    uint64_t committed{}, workingSet{};
};

HostMemory processMemory() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX data{};
    data.cb = sizeof(data);
    if (GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&data),data.cb))
        return {data.PrivateUsage,data.WorkingSetSize};
#endif
    return {};
}
} // namespace

void SoakRun::start(const std::filesystem::path& csv, unsigned interval) {
    if (!interval || interval > 60000) throw std::invalid_argument("Invalid soak interval");
    period = interval;
    timings.reserve(period);
    output.imbue(std::locale::classic());
    output.open(csv,std::ios::out | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create soak log. Use a new .csv file in a writable directory.");
    output << "Frame,WindowFrames,Seconds,Cuts,Submissions,FrameP50,FrameP95,FrameMax,DrainMs,GpuMsPerFrame,"
              "ActiveBytes,ReservedBytes,Allocations,Blocks,LocalUsage,LocalBudget,ProcessPrivate,WorkingSet,"
              "SurfaceRevision,TargetRevision,ActiveViewports,ResidentPairs,BytesUploaded,Promotions,Evictions,"
              "Cancelled,Failed,ValidationErrors\n" << std::fixed << std::setprecision(5) << std::flush;
    if (!output) throw std::runtime_error("Cannot write soak header");
    started = Clock::now();
}

void SoakRun::gpu(std::span<const cosmic::PassTiming> passes) {
    for (const auto& pass : passes) gpuSum += pass.milliseconds;
    ++timedViews;
}

void SoakRun::frame(cosmic::Renderer& renderer, double milliseconds, bool cut, bool last) {
    if (!std::isfinite(milliseconds) || milliseconds < 0) throw std::runtime_error("Invalid frame interval");
    timings.push_back(milliseconds);
    if (cut && completed) ++cuts;
    ++completed;
    if (!last && timings.size() < period) return;

    const auto now = Clock::now();
    renderer.waitIdle();
    const auto end = Clock::now();
    const auto seconds = std::chrono::duration<double>(end-started).count();
    const auto drain = std::chrono::duration<double,std::milli>(end-now).count();
    const auto info = renderer.info();
    const auto serial = renderer.sceneStats().submissionId;
    if (serial < previousSerial || serial-previousSerial < timings.size() ||
        (info.timestamps && timedViews != serial-previousSerial) || !std::isfinite(gpuSum))
        throw std::runtime_error("Inconsistent camera or timing counters in soak run");

    const auto memory = renderer.memoryStats();
    const auto textures = renderer.textureStats();
    const auto process = processMemory();
    uint64_t reserved{}, allocations{}, blocks{}, usage{}, budget{};
    for (const auto& heap : memory.heaps) {
        reserved += heap.reserved;
        allocations += heap.allocations;
        blocks += heap.blocks;
        if (heap.deviceLocal && memory.driverBudget) {
            usage += heap.usage;
            budget += heap.budget;
        }
    }

    std::ranges::sort(timings);
    const auto quantile = [&](double q) { return timings[size_t(std::ceil(q*timings.size()))-1]; };
    const auto errors = cosmic::Renderer::validationErrors();
    output << completed << ',' << timings.size() << ',' << seconds << ',' << cuts << ',' << serial << ','
           << quantile(.50) << ',' << quantile(.95) << ',' << timings.back() << ',' << drain << ',';
    if (timedViews) output << gpuSum/timings.size();
    output << ',' << memory.allocatedBytes() << ',' << reserved << ',' << allocations << ',' << blocks
           << ',' << usage << ',' << budget << ',' << process.committed << ',' << process.workingSet
           << ',' << info.surfaceRevision << ',' << info.targetRevision << ',' << info.activeViewports
           << ',' << textures.resident << ',' << textures.bytesUploaded << ',' << textures.promotions
           << ',' << textures.evictions << ',' << textures.cancelled << ',' << textures.failed << ','
           << errors << '\n' << std::flush;
    if (!output) throw std::runtime_error("Cannot write soak measurements");
    if (errors || textures.failed) throw std::runtime_error("Validation or texture read failed during soak");
    if (last)
        std::cout << "Soak complete " << completed << " frames, " << serial << " camera submissions, "
                  << seconds << " seconds\n";
    timings.clear();
    previousSerial = serial;
    cuts = 0;
    timedViews = 0;
    gpuSum = 0;
}
