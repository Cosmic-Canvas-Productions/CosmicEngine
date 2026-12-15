#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <mutex>
#include <optional>

namespace cosmic {

class FrameScheduler;

enum class PlaybackAction { Inspect, Pause, Resume, Step };
enum class PlaybackStatus { Completed, Stale, Invalid, Busy, Closed, Failed };

struct PlaybackState {
    uint64_t revision{}; // Control changes and resets, independent of automatic ticks.
    uint64_t frames{}, ticks{};
    double seconds{};
    bool paused{};
};

struct PlaybackReply {
    PlaybackStatus status;
    // Present only when a logical frame finished. No borrowed world data.
    std::optional<PlaybackState> state;
};

// Opt-in native boundary for editor and tool clients. Submit from any thread,
// but never wait on the thread advancing the simulation. One request per new
// frame, in arrival order. Only completion publishes an acknowledgement.
class Playback final {
public:
    static constexpr size_t capacity = 32;
    [[nodiscard]] std::future<PlaybackReply> request(PlaybackAction action,
                                                    std::optional<uint64_t> expectedRevision = {});
private:
    friend class FrameScheduler;
    Playback() = default;
    struct Request {
        PlaybackAction action;
        std::optional<uint64_t> revision;
        std::promise<PlaybackReply> reply;
    };

    std::mutex mutex;
    std::array<std::optional<Request>,capacity> queue;
    size_t head{}, count{};
    bool closed{};
    std::atomic_bool waiting{};
    // Only the frame thread touches the current request.
    std::optional<Request> current;
    PlaybackStatus status{};

    void begin(FrameScheduler& loop, bool fixedUpdate);
    void complete(const FrameScheduler& loop);
    void close(bool failed);
};

} // namespace cosmic
