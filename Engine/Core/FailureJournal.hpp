#pragma once

#include "Telemetry.hpp"

namespace cosmic::failure {

// The supervising local process owns the backing memory and writes the
// report after exit. No handler, file I/O, untrusted text or pointers cross
// this boundary. The mapping is optional and never opened by the MCP tools.
enum class Phase : uint32_t {
    None=0,
#define COSMIC_JOURNAL_PHASE(symbol,label) symbol,
#include "FailureLayout.inc"
#undef COSMIC_JOURNAL_PHASE
};
inline constinit std::atomic_bool connected{};
inline bool enabled() noexcept { return connected.load(std::memory_order_relaxed); }
void connect() noexcept;
void record(Phase phase, trace::Kind kind, trace::Ids ids, uint64_t value=0, uint64_t durationNs=0) noexcept;
void signal(Phase phase, uint64_t value, uint64_t submission=0) noexcept;

} // namespace cosmic::failure
