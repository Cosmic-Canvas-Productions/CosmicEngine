#pragma once

#include <chrono>
#include <cstdint>

namespace cosmic {

struct FixedStepConfig {
    uint32_t hertz = 60;
    uint32_t maxCatchUpSteps = 6;
    uint64_t tickLimit{}; // Optional end of a run. Zero leaves the clock unbounded.
};

struct StepBatch {
    uint32_t count{};
    uint64_t dropped{}; // Whole ticks discarded to bound interactive catch-up.
};

// One clock per simulation. Only the caller samples real time. The fractional
// phase is measured in billionths of a tick, so rates such as 120 Hz never
// need a rounded tick duration. No window, renderer or global clock required.
class FixedStepClock final {
public:
    explicit FixedStepClock(FixedStepConfig config = {});
    [[nodiscard]] StepBatch advance(std::chrono::nanoseconds elapsed);
    // Scripted playback supplies an exact number of ticks per logical frame.
    // This leaves the interactive phase alone and bypasses the catch-up cap.
    [[nodiscard]] StepBatch advanceTicks(uint32_t count);
    // Inspect exactly one more state while paused.
    [[nodiscard]] StepBatch step();

    void setPaused(bool value) noexcept { stopped = value; }
    bool paused() const noexcept { return stopped; }
    void reset() noexcept; // Clear time and phase, preserving the pause state.

    uint64_t ticks() const noexcept { return total; }
    bool atTickLimit() const noexcept { return config.tickLimit && total == config.tickLimit; }
    double seconds() const noexcept { return double(total) / config.hertz; }
    double stepSeconds() const noexcept { return 1.0 / config.hertz; }
    double alpha() const noexcept { return double(phase) / units; }

    // Smallest future interval that can make advance() yield a tick.
    // Leave wake-up and elapsed time sampling to the host. A paused or
    // finished clock has no scheduled deadline.
    std::chrono::nanoseconds untilNextTick() const noexcept {
        if (stopped || atTickLimit()) return std::chrono::nanoseconds::max();
        return std::chrono::nanoseconds((units-phase+config.hertz-1)/config.hertz);
    }

private:
    static constexpr uint64_t units = 1'000'000'000;
    FixedStepConfig config;
    uint64_t total{}, phase{};
    bool stopped{};
    StepBatch commit(uint32_t count);
};

} // namespace cosmic
