#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>

namespace cosmic {

struct ScratchStats {
    size_t liveBytes{}, peakLive{}, reservedBytes{}, peakReserved{}, cachedBytes{};
    size_t liveBlocks{};
    uint64_t requests{}, upstreamAllocations{}, failures{};
};

// Exclusive, reusable PMR storage for a command, frame or joined job. Small
// requests share one lazily allocated bump page. The last page deallocation
// resets its cursor. Bursts use individually charged upstream allocations
// and are returned immediately. The cap covers both cached and burst bytes.
// Use separate arenas for concurrent jobs. Destroy clients before the arena.
class ScratchArena final : public std::pmr::memory_resource {
public:
    ScratchArena(size_t byteLimit, size_t cacheLimit,
                 std::pmr::memory_resource* upstream = std::pmr::get_default_resource());
    ~ScratchArena() override;
    ScratchArena(const ScratchArena&) = delete;
    ScratchArena& operator=(const ScratchArena&) = delete;

    [[nodiscard]] size_t limit() const noexcept { return budget; }
    [[nodiscard]] ScratchStats stats() const noexcept { return counters; }
    // Releases an idle page. Never invalidates any live allocation.
    [[nodiscard]] bool trim() noexcept;

private:
    void* do_allocate(size_t bytes, size_t alignment) override;
    void do_deallocate(void* p, size_t bytes, size_t alignment) noexcept override;
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
    void* request(size_t bytes, size_t alignment);
    const size_t budget, retention;
    std::pmr::memory_resource* const source;
    ScratchStats counters;
    std::byte* page{};
    size_t offset{}, pageUsers{};
};

} // namespace cosmic
