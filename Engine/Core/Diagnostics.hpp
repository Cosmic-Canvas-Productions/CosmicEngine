#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

namespace cosmic {

struct AllocationStats {
    size_t bytes{}, peakBytes{}, allocations{}, peakAllocations{};
    uint64_t totalAllocations{}, failures{};
};

// A scoped accounting and budget boundary for PMR containers. The upstream
// resource must outlive this one. All clients must be destroyed before it.
class TrackingResource final : public std::pmr::memory_resource {
public:
    explicit TrackingResource(size_t byteLimit = std::numeric_limits<size_t>::max(),
                              std::pmr::memory_resource* upstream = std::pmr::get_default_resource());
    AllocationStats stats() const;
private:
    void* do_allocate(size_t bytes, size_t alignment) override;
    void do_deallocate(void* p, size_t bytes, size_t alignment) override;
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

    const size_t limit;
    std::pmr::memory_resource* const source;
    mutable std::mutex mutex;
    AllocationStats current;
};

enum class Severity { Info, Warning, Error };

enum class LogPhase : uint8_t { None, Bind, Start, Ready, FixedUpdate, Stop, Dispose, Commit, Physics, AfterPhysics, GameUI };

// No borrowed references or pointers. The source remains meaningful after
// the corresponding play session ends or the edited scene changes.
struct LogSource {
    uint64_t generation{}, tick{}, object{}, script{};
    LogPhase phase{};
    bool failed{};
    bool operator==(const LogSource&) const = default;
};

struct LogRecord {
    static constexpr size_t categoryCapacity = 48;
    static constexpr size_t messageCapacity = 512;
    uint64_t sequence{};
    std::chrono::steady_clock::time_point timestamp{};
    LogSource source{};
    Severity severity{};
    bool truncated{};
    std::string_view category() const noexcept { return {tag.data(),tagLength}; }
    std::string_view message() const noexcept { return {text.data(),textLength}; }
private:
    friend class DiagnosticLog;
    std::array<char,categoryCapacity> tag{};
    std::array<char,messageCapacity> text{};
    uint8_t tagLength{};
    uint16_t textLength{};
};

struct LogPage {
    uint64_t next{};   // Last sequence copied, or the input cursor if empty.
    uint64_t latest{}; // Highest sequence at the time of this read.
    uint64_t missed{}; // Overwritten since the cursor, excluding unread pages.
    size_t count{};
};

struct LogSnapshot {
    std::vector<LogRecord> records;
    uint64_t missed{}; // Records after the requested cursor already overwritten.
};

// Fixed storage on the write path. Readers own their snapshots and may pass
// the last sequence back as a cursor without holding the producer lock.
class DiagnosticLog final {
public:
    explicit DiagnosticLog(size_t capacity = 256,
                           std::pmr::memory_resource* storage = std::pmr::get_default_resource());
    void write(Severity severity, std::string_view category, std::string_view message,
               LogSource source = {}, bool shortened = false);
    // Copies the earliest surviving entries after the cursor, oldest first.
    // Supply an empty span to inspect counters without consuming anything.
    LogPage readInto(uint64_t after, std::span<LogRecord> destination) const;
    LogSnapshot read(uint64_t after = 0) const;
private:
    mutable std::mutex mutex;
    std::pmr::vector<LogRecord> ring;
    uint64_t written{};
};

} // namespace cosmic
