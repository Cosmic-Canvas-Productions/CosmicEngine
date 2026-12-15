#include "FixedStepClock.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace cosmic {

FixedStepClock::FixedStepClock(FixedStepConfig settings) : config(settings) {
    // Up to one tick per nanosecond. Both products in advance() then fit
    // in uint64_t even for nanoseconds::max().
    if (!config.hertz || config.hertz > units || !config.maxCatchUpSteps)
        throw std::invalid_argument("Invalid simulation frequency or catch-up limit");
}

void FixedStepClock::reset() noexcept {
    total = phase = 0;
}

StepBatch FixedStepClock::commit(uint32_t count) {
    if (config.tickLimit) count = uint32_t(std::min<uint64_t>(count,config.tickLimit-total));
    if (count > std::numeric_limits<uint64_t>::max() - total)
        throw std::overflow_error("Simulation tick counter exhausted");
    total += count;
    if (atTickLimit()) phase = 0;
    return {count};
}

StepBatch FixedStepClock::advance(std::chrono::nanoseconds elapsed) {
    if (elapsed.count() < 0) throw std::invalid_argument("Negative simulation interval");
    if (stopped) return {};
    const auto ns = uint64_t(elapsed.count());
    const auto fraction = phase + (ns % units) * config.hertz;
    const auto due = (ns / units) * config.hertz + fraction / units;
    auto batch = commit(uint32_t(std::min<uint64_t>(due, config.maxCatchUpSteps)));
    // Future elapsed time lies beyond this recording. Keep the final
    // state exact even when the last batch fills the catch-up cap.
    if (atTickLimit()) return batch;
    batch.dropped = due - batch.count;
    phase = fraction % units;
    return batch;
}

StepBatch FixedStepClock::advanceTicks(uint32_t count) {
    return stopped ? StepBatch{} : commit(count);
}

StepBatch FixedStepClock::step() {
    if (!stopped) throw std::logic_error("Pause the simulation before single stepping");
    if (atTickLimit()) throw std::logic_error("The simulation reached its tick limit");
    return commit(1);
}

} // namespace cosmic
