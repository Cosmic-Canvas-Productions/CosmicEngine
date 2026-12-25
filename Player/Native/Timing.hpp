#pragma once

#include <Core/TraceOutput.hpp>
#include <Diagnostics/Benchmark.hpp>
#include <chrono>

namespace cosmic::player {

struct LaunchTimes {
    uint64_t processToEntryNs=UINT64_MAX,manifestNs=UINT64_MAX,scriptsNs=UINT64_MAX,nativeCallNs{};
};
static_assert(sizeof(LaunchTimes)==32);

// Times through the native call are measured by the managed Stopwatch.
// Native elapsed intervals begin at entry to the C host. Hardware timestamps
// keep their original time domain and are never subtracted from CPU times.
struct RunTiming {
    using Clock=std::chrono::steady_clock;
    const Clock::time_point entry=Clock::now();
    LaunchTimes launch;
    uint64_t firstSubmit=UINT64_MAX,firstWindowSubmit=UINT64_MAX;
    uint64_t firstSubmitId=UINT64_MAX,firstWindowId=UINT64_MAX;
    uint64_t droppedTicks{},droppedEvents{},retries{},submitted{},held{};
    uint64_t profileMissed=UINT64_MAX;
    bool interactive{},tracing{};
    diagnostics::PresentationSummary output;

    void submit(uint64_t id,bool window) noexcept {
        ++submitted;
        if (firstSubmit!=UINT64_MAX && (!window || firstWindowSubmit!=UINT64_MAX)) return;
        const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-entry).count();
        const auto offset=launch.nativeCallNs+uint64_t(elapsed);
        if (firstSubmit==UINT64_MAX) { firstSubmit=offset; firstSubmitId=id; }
        if (window && firstWindowSubmit==UINT64_MAX) { firstWindowSubmit=offset; firstWindowId=id; }
    }

    std::string report(const trace::Recorder& recorder) const {
        const auto& shown=output.firstVisible;
        const auto& first=output.firstReported;
        auto measured=[](uint64_t value) {return value ? value : UINT64_MAX;};
        const trace::Measurement metrics[]={
            {"processToManagedEstimateNs",launch.processToEntryNs},
            {"manifestReadyFromEntryNs",launch.manifestNs},
            {"scriptsReadyFromEntryNs",launch.scriptsNs},
            {"nativeCallFromEntryNs",launch.nativeCallNs},
            {"firstSubmitFromEntryNs",firstSubmit},
            {"firstSubmission",firstSubmitId},
            {"firstWindowSubmitFromEntryNs",firstWindowSubmit},
            {"firstWindowSubmission",firstWindowId},
            {"interactive",interactive ? 1u : 0u},{"framesSubmitted",submitted},{"renderRetries",retries},
            {"heldFrames",held},{"droppedTicks",droppedTicks},{"droppedEvents",droppedEvents},
            {"profileTicksMissed",profileMissed},
            {"feedbackActive",output.final.active ? 1u : 0u},
            {"presentationRequests",output.requested},{"presentationReports",output.reported},
            {"unreportedPresentations",output.requested>=output.reported ? output.requested-output.reported : 0},
            {"pendingPresentations",output.final.pending},{"visibleReports",output.visible},
            {"firstReportedSubmission",measured(first.submissionId)},
            {"firstReportedTimeDomain",first.submissionId ? first.timeDomainId : UINT64_MAX},
            {"firstReportedSurface",first.submissionId ? first.surfaceRevision : UINT64_MAX},
            {"firstReportedQueueEndNs",measured(first.queueEndNs)},
            {"firstReportedPixelOutNs",measured(first.firstPixelOutNs)},
            {"firstVisibleSubmission",measured(shown.submissionId)},
            {"firstVisibleSurface",shown.submissionId ? shown.surfaceRevision : UINT64_MAX},
            {"firstVisibleTimeDomain",shown.submissionId ? shown.timeDomainId : UINT64_MAX},
            {"firstVisiblePixelNs",measured(shown.firstPixelVisibleNs)}
        };
        return trace::json(recorder,0,trace::Recorder::maxCapacity,true,metrics);
    }
};
} // namespace cosmic::player
