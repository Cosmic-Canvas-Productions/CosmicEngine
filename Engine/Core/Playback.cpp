#include "Playback.hpp"
#include "FrameScheduler.hpp"

#include <stdexcept>

namespace cosmic {

std::future<PlaybackReply> Playback::request(PlaybackAction action, std::optional<uint64_t> expectedRevision) {
    Request item{action,expectedRevision,{}};
    auto reply = item.reply.get_future();
    std::lock_guard lock(mutex);
    if (closed || count == capacity) {
        item.reply.set_value({closed ? PlaybackStatus::Closed : PlaybackStatus::Busy,{}});
    } else {
        queue[(head+count)%capacity].emplace(std::move(item));
        ++count;
        waiting.store(true,std::memory_order_release);
    }
    return reply;
}

void Playback::begin(FrameScheduler& loop, bool fixedUpdate) {
    if (!waiting.load(std::memory_order_acquire)) return;
    {
        // A producer can be preempted while holding the queue. Try again on
        // the next frame instead of stalling gameplay.
        std::unique_lock lock(mutex,std::try_to_lock);
        if (!lock || !count) return;
        current = std::move(queue[head]);
        queue[head].reset();
        head = (head+1)%capacity;
        --count;
        waiting.store(count != 0,std::memory_order_release);
    }
    if (!current) throw std::logic_error("Missing queued playback request");
    status = PlaybackStatus::Completed;
    if (current->revision && *current->revision != loop.revision()) {
        status = PlaybackStatus::Stale;
        return;
    }
    if (current->action == PlaybackAction::Inspect) return;
    if (!fixedUpdate || loop.stepPending()) {
        status = PlaybackStatus::Invalid;
        return;
    }
    switch (current->action) {
    case PlaybackAction::Pause: loop.control(SimulationCommand::Pause); break;
    case PlaybackAction::Resume: loop.control(SimulationCommand::Resume); break;
    case PlaybackAction::Step:
        // A step request must never report success before its tick.
        if (loop.held() || !loop.simulation().paused() || loop.atTickLimit()) status = PlaybackStatus::Invalid;
        else loop.control(SimulationCommand::Step);
        break;
    default: status = PlaybackStatus::Invalid; break;
    }
}

void Playback::complete(const FrameScheduler& loop) {
    if (!current) return;
    const auto& clock = loop.simulation();
    const PlaybackState state{loop.revision(),loop.completed(),clock.ticks(),clock.seconds(),clock.paused()};
    current->reply.set_value({status,state});
    current.reset();
}

void Playback::close(bool failed) {
    std::lock_guard lock(mutex);
    closed = true;
    if (current) {
        current->reply.set_value({failed ? PlaybackStatus::Failed : PlaybackStatus::Closed,{}});
        current.reset();
    }
    for (auto& entry : queue) {
        if (!entry) continue;
        entry->reply.set_value({PlaybackStatus::Closed,{}});
        entry.reset();
    }
    count = 0;
    waiting.store(false,std::memory_order_release);
}

} // namespace cosmic
