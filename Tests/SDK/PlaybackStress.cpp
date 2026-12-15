#include <Application/Application.hpp>
#include <Core/Playback.hpp>
#include <SDL3/SDL_main.h>

#include <array>
#include <atomic>
#include <barrier>
#include <iostream>
#include <latch>
#include <stdexcept>
#include <thread>

namespace {
using namespace cosmic;

void exercise() {
    // All four clients inspect the same paused world, then submit a step for
    // that revision. One wins, and three see a stale control revision.
    constexpr size_t clients = 4;
    constexpr uint64_t rounds = 5'000;
    Application app({.mode = WindowMode::Offscreen,.schedule = {{120,12},4}});
    const auto agent = app.enablePlayback();
    app.control(SimulationCommand::Pause);
    std::barrier gate(clients);
    std::latch start(1);
    std::atomic_uint64_t accepted{}, stale{}, errors{}, completed{};
    std::array<std::jthread,clients> workers;
    ApplicationCallbacks game;
    uint64_t ticks{};
    const auto initial = app.memory();
    auto client = [&] {
        start.wait();
        try {
            for (uint64_t i = 0; i < rounds; ++i) {
                const auto before = agent->request(PlaybackAction::Inspect).get();
                if (before.status != PlaybackStatus::Completed || !before.state ||
                    before.state->revision != i+1 || before.state->ticks != i || !before.state->paused)
                    throw std::runtime_error("Invalid initial state");
                gate.arrive_and_wait();
                const auto result = agent->request(PlaybackAction::Step,before.state->revision).get();
                if (result.status == PlaybackStatus::Completed) ++accepted;
                else if (result.status == PlaybackStatus::Stale) ++stale;
                else throw std::runtime_error("Unexpected step response");
                if (!result.state || result.state->ticks != i+1 || result.state->revision != i+2 ||
                    !result.state->paused || result.state->frames <= before.state->frames)
                    throw std::runtime_error("Step returned an inconsistent state");
                gate.arrive_and_wait();
            }
        } catch (...) {
            ++errors;
            gate.arrive_and_drop();
        }
        ++completed;
    };
    game.start = [&] {
        size_t count{};
        try {
            for (auto& worker : workers) {
                worker = std::jthread(client);
                ++count;
            }
        } catch (...) {
            for (; count < clients; ++count) gate.arrive_and_drop();
            start.count_down();
            throw;
        }
        start.count_down();
    };
    game.frame.fixedUpdate = [&](const FixedTime& time) {
        if (time.tick != ++ticks || time.tick != app.simulation().ticks()) ++errors;
    };
    game.frame.render = [&](const FrameTime& frame) {
        if (completed == clients) app.requestExit();
        if (!frame.attempt && frame.index%32 == 1) return FrameResult::Subframe;
        if (!frame.attempt && frame.index%8192 == 0) return FrameResult::Retry;
        if (frame.index%8 == 0) std::this_thread::yield();
        return FrameResult::Complete;
    };
    game.stop = [&] { for (auto& worker : workers) worker.join(); };
    const auto stats = app.run(game);
    const auto final = app.memory();
    std::cout << clients*rounds*2 << " requests, " << accepted << " accepted steps, " << stale << " stale, "
              << errors << " errors, " << stats.frames << " frames, " << stats.subframes << " subframes, "
              << stats.retries << " retries, " << ticks << " ticks, " << final.totalAllocations-initial.totalAllocations
              << " additional application PMR allocations\n";
    if (errors || accepted != rounds || stale != rounds*(clients-1) || ticks != rounds || stats.fixedTicks != ticks ||
        !stats.subframes || !stats.retries || final.totalAllocations != initial.totalAllocations ||
        agent->request(PlaybackAction::Inspect).get().status != PlaybackStatus::Closed)
        throw std::runtime_error("Playback stress check failed");
}
} // namespace

int main(int, char**) {
    try {
        exercise();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
