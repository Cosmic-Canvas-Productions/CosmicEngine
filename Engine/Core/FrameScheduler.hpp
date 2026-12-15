#pragma once

#include "FixedStepClock.hpp"
#include <functional>
#include <memory>

namespace cosmic {

class Playback;

struct FrameSchedule {
    FixedStepConfig simulation{};
    uint32_t scriptedTicks{}; // Zero selects elapsed time.
};

struct FrameTime {
    uint64_t index{}; // Completed logical frames, independent of GPU submissions.
    std::chrono::nanoseconds elapsed{};
    StepBatch steps{};
    double alpha{};
    uint64_t attempt{}; // Zero on the first attempt, including multi-sample frames.
    bool held{}; // The owner suspended simulation for the remainder of this frame.
};

struct FixedTime {
    uint64_t tick{}; // One-based tick being executed.
    double seconds{}; // Simulation time at the end of this tick.
    double deltaSeconds{};
};

enum class FrameResult { Complete, Retry, Subframe };
enum class SimulationCommand { Pause, Resume, Step, Reset };

struct FrameCallbacks {
    // Apply commands and sample input once, before the simulation advances.
    std::function<void(const FrameTime&)> begin;
    std::function<void(const FixedTime&)> fixedUpdate;
    std::function<void(const FrameTime&)> update;
    // A retry or accepted subframe only repeats this phase.
    std::function<FrameResult(const FrameTime&)> render;
};

// Main-thread scheduler. A callback failure is terminal: game-side mutations
// cannot be rolled back by replaying the frame. Use Retry for surface recovery.
class FrameScheduler final {
public:
    explicit FrameScheduler(FrameSchedule schedule = {});
    ~FrameScheduler();
    FrameScheduler(const FrameScheduler&) = delete;
    FrameScheduler& operator=(const FrameScheduler&) = delete;

    // Measure elapsed between starts of logical frames. While pending(),
    // pass zero. Render repeats retain the original timing and tick batch.
    [[nodiscard]] FrameResult advance(std::chrono::nanoseconds elapsed, const FrameCallbacks& callbacks);
    // Valid between completed frames and inside begin(). Step queues one
    // paused tick. Reset and Resume cancel an unconsumed step.
    void control(SimulationCommand command);
    // Elapsed-time mode only. Call from begin or fixedUpdate to keep
    // drawing without advancing past an unresolved world change. Retain
    // the last completed tick, pause mode and any unconsumed single step.
    // Time spent held never becomes a later catch-up batch.
    void holdSimulation();
    bool held() const noexcept { return frame.held; }
    // Create before starting the loop. Clients keep the endpoint, never a
    // reference to this scheduler. Pending requests close on shutdown.
    std::shared_ptr<Playback> enablePlayback();
    uint64_t revision() const noexcept { return controlRevision; }
    const FixedStepClock& simulation() const noexcept { return clock; }
    uint64_t completed() const noexcept { return frame.index; }
    StepBatch lastSteps() const noexcept { return frame.steps; }
    bool pending() const noexcept { return frame.attempt != 0; }
    bool stepPending() const noexcept { return stepRequested; }
    bool atTickLimit() const noexcept { return clock.atTickLimit(); }

private:
    friend class Application;
    void closePlayback();
    std::shared_ptr<Playback> playback;
    uint64_t controlRevision{};
    enum class Phase { Idle, Begin, Fixed, Processing, Failed };
    FixedStepClock clock;
    uint32_t scriptedTicks;
    FrameTime frame;
    Phase phase = Phase::Idle;
    bool stepRequested{}, discardElapsed{};
};

} // namespace cosmic
