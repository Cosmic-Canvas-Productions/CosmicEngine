#pragma once

#include "Telemetry.hpp"

namespace cosmic::trace {

// A bounded set of named counters or timings retained outside the event
// ring. UINT64_MAX denotes a missing measurement and becomes JSON null.
struct Measurement {
    std::string_view name;
    uint64_t value;
};

std::string json(const Recorder& recorder,uint64_t after,size_t limit,bool totals,
                 std::span<const Measurement> summary);

} // namespace cosmic::trace
