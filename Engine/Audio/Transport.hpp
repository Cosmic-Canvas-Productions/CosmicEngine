#pragma once

#include "Mixer.hpp"

#include <atomic>

namespace cosmic::audio {

// Values are stereo frames at 48 kHz. The device never waits for a tick.
// An empty queue first buffers 'start' frames. If delay exceeds 'ceiling'
// after a stall the reader keeps recent audio and fades it in again.
struct TransportLimits {
    uint32_t capacity=8192, start=1600, ceiling=4800, fade=64;
};

struct Delivery {
    uint64_t accepted{},rejected{},played{},skipped{},missing{},underruns{};
    uint32_t queued{};
};

// Exactly one writer (the owner of a mixer) and one reader (device thread).
// A frame is owned by only one side at a time. Neither side waits, allocates,
// locks, handles files or calls into managed code.
class Transport final {
public:
    explicit Transport(TransportLimits limits={});
    Transport(const Transport&)=delete;
    Transport& operator=(const Transport&)=delete;

    // Writer. A false result leaves the entire span out of the ring.
    [[nodiscard]] bool push(std::span<const Stereo>) noexcept;
    // Invalidate queued frames. The reader frees their storage at its next
    // pull. Data already handed to the operating system cannot be recalled.
    void clear() noexcept;
    uint32_t writable() const noexcept;

    // Reader. Always fills the output, including silence during buffering.
    // Returns the number of frames actually taken from the queue.
    uint32_t pull(std::span<Stereo>) noexcept;

    // Exclusive owner, while both endpoints are stopped. Frees all
    // pending storage immediately and preserves the delivery counters.
    void discard() noexcept;

    // Live counters may advance independently while sampled.
    Delivery delivery() const noexcept;
    TransportLimits limits() const noexcept { return config; }

private:
    // The positions are wrapping, monotonically increasing frame counters.
    // A power-of-two ring preserves alignment across counter rollover.
    struct Writer {
        std::atomic_uint64_t end{},cut{},rejected{};
    };
    struct Reader {
        std::atomic_uint64_t start{},played{},skipped{},missing{},underruns{};
        uint64_t seen{};
        uint32_t ramp{};
        bool running{};
    };
    TransportLimits config;
    std::vector<Stereo> samples;
    // Leave at least one full cache line between independently written
    // data, even when a host embeds this object in unaligned storage.
    [[maybe_unused]] std::array<std::byte,64> afterConfig{};
    Writer writer;
    [[maybe_unused]] std::array<std::byte,64> afterWriter{};
    Reader reader;
};

} // namespace cosmic::audio
