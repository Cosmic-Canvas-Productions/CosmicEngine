#include <Core/FrameScheduler.hpp>
#include <Core/Playback.hpp>
#include <Core/WorkBatch.hpp>

#include <iostream>
#include <stdexcept>

namespace {
using namespace cosmic;
using namespace std::chrono_literals;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

PlaybackReply ready(std::future<PlaybackReply>& result, PlaybackStatus expected) {
    check(result.wait_for(0s) == std::future_status::ready, "Missing playback response");
    auto reply = result.get();
    check(reply.status == expected, "Unexpected playback status");
    return reply;
}

void transaction() {
    FrameScheduler engine({{120,12},4});
    auto client = engine.enablePlayback();
    uint64_t ticks{};
    FrameCallbacks game;
    game.fixedUpdate = [&](const auto&) { ++ticks; };
    game.render = [](const FrameTime& frame) {
        if (frame.index == 2 && frame.attempt == 0) return FrameResult::Retry;
        if (frame.index == 2 && frame.attempt == 1) return FrameResult::Subframe;
        return FrameResult::Complete;
    };
    auto complete = [&] { check(engine.advance(10ms,game) == FrameResult::Complete,"Frame incomplete"); };
    auto inspect = client->request(PlaybackAction::Inspect);
    complete();
    const auto initial = ready(inspect,PlaybackStatus::Completed);
    check(initial.state && initial.state->ticks == 4 && !initial.state->paused, "Wrong initial state");
    auto pause = client->request(PlaybackAction::Pause,initial.state->revision);
    complete();
    const auto stopped = ready(pause,PlaybackStatus::Completed);
    check(stopped.state && stopped.state->paused && ticks == 4, "Pause came too late");

    auto step = client->request(PlaybackAction::Step,stopped.state->revision);
    auto duplicate = client->request(PlaybackAction::Step,stopped.state->revision);
    check(engine.advance(0ns,game) == FrameResult::Retry && ticks == 5,"Step did not run");
    check(engine.advance(1s,game) == FrameResult::Subframe && ticks == 5,"Retry replayed a command");
    check(step.wait_for(0s) == std::future_status::timeout,"Acknowledged an incomplete frame");
    complete();
    const auto advanced = ready(step,PlaybackStatus::Completed);
    check(advanced.state && advanced.state->ticks == 5 && advanced.state->frames == 3 && advanced.state->paused,
          "Step returned a speculative state");
    complete();
    check(ready(duplicate,PlaybackStatus::Stale).state->ticks == 5 && ticks == 5, "Repeated a stale command");

    auto resume = client->request(PlaybackAction::Resume,advanced.state->revision);
    engine.control(SimulationCommand::Reset); // A human replaced the world first.
    complete();
    const auto replaced = ready(resume,PlaybackStatus::Stale);
    check(replaced.state && replaced.state->ticks == 0 && replaced.state->paused,"Edited a replacement world");

    engine.control(SimulationCommand::Resume);
    auto invalid = client->request(PlaybackAction::Step);
    complete();
    check(ready(invalid,PlaybackStatus::Invalid).state->ticks == 4,"Step allowed during play");
}

void pressure() {
    std::shared_ptr<Playback> client;
    std::array<std::future<PlaybackReply>,Playback::capacity> requests;
    {
        FrameScheduler engine;
        client = engine.enablePlayback();
        WorkBatch workers(4);
        workers.run(requests.size(),[&](size_t i) { requests[i] = client->request(PlaybackAction::Inspect); });
        auto excess = client->request(PlaybackAction::Inspect);
        check(!ready(excess,PlaybackStatus::Busy).state, "Busy client got fake state");
        FrameCallbacks game;
        game.render = [](const auto&) { return FrameResult::Complete; };
        for (size_t i = 0; i < requests.size(); ++i)
            check(engine.advance(0ns,game) == FrameResult::Complete,"Failed to drain playback commands");
        std::array<bool,Playback::capacity> seen{};
        for (auto& request : requests) {
            const auto response = ready(request,PlaybackStatus::Completed);
            const auto frame = response.state.value().frames;
            check(!seen.at(frame-1),"Two commands acknowledged for one frame");
            seen[frame-1] = true;
        }
        auto rejected = client->request(PlaybackAction::Pause);
        (void)engine.advance(0ns,game);
        (void)ready(rejected,PlaybackStatus::Invalid);
        for (auto& request : requests) request = client->request(PlaybackAction::Inspect);
    }
    for (auto& request : requests) check(!ready(request,PlaybackStatus::Closed).state,"Pending state survived");
    auto late = client->request(PlaybackAction::Inspect);
    (void)ready(late,PlaybackStatus::Closed);
}

void failedFrame() {
    FrameScheduler engine;
    auto client = engine.enablePlayback();
    auto current = client->request(PlaybackAction::Inspect);
    auto queued = client->request(PlaybackAction::Inspect);
    FrameCallbacks game;
    game.render = [](const auto&) -> FrameResult { throw std::runtime_error("Renderer failed"); };
    try { (void)engine.advance(1ms,game); }
    catch (const std::runtime_error&) {}
    check(!ready(current,PlaybackStatus::Failed).state,"Failed frame exposed new state");
    (void)ready(queued,PlaybackStatus::Closed);
}

void limit() {
    FrameScheduler engine({{120,12,3},4});
    auto client = engine.enablePlayback();
    FrameCallbacks game;
    game.fixedUpdate = [](const FixedTime&) {};
    game.render = [](const FrameTime&) { return FrameResult::Complete; };
    (void)engine.advance(0ns,game);
    auto pause = client->request(PlaybackAction::Pause);
    (void)engine.advance(0ns,game);
    (void)ready(pause,PlaybackStatus::Completed);
    auto step = client->request(PlaybackAction::Step);
    (void)engine.advance(0ns,game);
    (void)ready(step,PlaybackStatus::Invalid);
    check(engine.simulation().ticks() == 3, "Playback stepped past the recording");
}
} // namespace

int main() {
    try {
        transaction();
        pressure();
        failedFrame();
        limit();
        std::cout << "Revision checks, stepping, retries, concurrent requests, pressure and shutdown passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
