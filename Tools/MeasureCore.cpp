#include <Application/Application.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

// Release microbenchmark. Include dispatch, timing and input but no renderer,
// file I/O or console output in the measured interval. Sample batches to avoid
// measuring a high-resolution clock call per very short scheduler operation.
namespace {
using namespace cosmic;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr size_t samples = 201, warmup = 4;
using Durations = std::array<double,samples>;

void report(std::string_view label, Durations times, uint64_t batch, uint64_t ticks) {
    std::ranges::sort(times);
    std::cout << label << " frames=" << samples*batch << " batch=" << batch
              << " ticks(including warmup)=" << ticks
              << " ns/frame (batch averages) median=" << times[100]
              << " p95=" << times[190] << " p99=" << times[198] << '\n';
}

void scheduler() {
    FrameScheduler loop({{120,12}});
    FrameCallbacks callbacks;
    uint64_t ticks{}, updates{};
    callbacks.fixedUpdate = [&](const FixedTime& tick) { ticks += tick.tick == ticks+1; };
    callbacks.update = [&](const FrameTime&) { ++updates; };
    callbacks.render = [](const FrameTime&) { return FrameResult::Complete; };
    constexpr uint64_t batch = 8192;
    Durations times{};
    for (size_t i = 0; i < samples+warmup; ++i) {
        const auto start = Clock::now();
        for (size_t j = 0; j < batch; ++j) {
            if (loop.advance(j%2 ? 12ms : 13ms,callbacks) != FrameResult::Complete)
                throw std::runtime_error("Incomplete benchmark frame");
        }
        const auto finish = Clock::now();
        if (i >= warmup) times[i-warmup] = std::chrono::duration<double,std::nano>(finish-start).count()/batch;
    }
    if (ticks != (samples+warmup)*batch*3/2 || updates != (samples+warmup)*batch)
        throw std::runtime_error("Scheduler skipped work");
    report("Scheduler, alternating 12/13 ms",times,batch,ticks);
}

void application(bool window) {
    const uint64_t batch = window ? 128 : 4096;
    const auto frames = batch*(samples+warmup);
    Application app({.width = 320, .height = 180, .mode = window ? WindowMode::Hidden : WindowMode::Offscreen,
                     .schedule = {{120,12},4}, .frameLimit = frames});
    const auto id = window ? SDL_GetWindowID(app.window()) : 0;
    uint64_t ticks{}, inputs{}, held{};
    auto push = [&](bool down) {
        SDL_Event event{};
        event.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.windowID = id;
        event.key.scancode = SDL_SCANCODE_D;
        event.key.down = down;
        if (!SDL_PushEvent(&event)) throw std::runtime_error("Input injection failed");
    };
    Durations times{};
    Clock::time_point start{};
    AllocationStats initial{};
    ApplicationCallbacks callbacks;
    callbacks.start = [&] { if (window) push(true); };
    callbacks.input = [&](const SDL_Event& event) {
        if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) ++inputs;
    };
    callbacks.frame.fixedUpdate = [&](const FixedTime&) { ++ticks; };
    callbacks.frame.update = [&](const FrameTime&) {
        constexpr KeyAxis movement{{SDL_SCANCODE_A,SDL_SCANCODE_LEFT},{SDL_SCANCODE_D,SDL_SCANCODE_RIGHT}};
        held += app.keyboard().axis(movement) > 0;
    };
    callbacks.frame.render = [&](const FrameTime& frame) {
        if (window && frame.index+1 < frames) push((frame.index+1)%2 == 0);
        if ((frame.index+1)%batch == 0) {
            const auto group = (frame.index+1)/batch;
            if (group == warmup) initial = app.memory();
            const auto now = Clock::now();
            if (group > warmup)
                times[group-warmup-1] = std::chrono::duration<double,std::nano>(now-start).count()/double(batch);
            start = now;
        }
        return FrameResult::Complete;
    };
    const auto stats = app.run(callbacks);
    const auto final = app.memory();
    if (stats.frames != frames || stats.droppedEvents || ticks != 4*frames ||
        (window && (inputs != frames || held != frames/2))) throw std::runtime_error("Application skipped work");
    report(window ? "Hidden window + one injected key event" : "Offscreen host",times,batch,ticks);
    std::cout << "  Application PMR active=" << final.bytes << " peak=" << final.peakBytes
              << " allocations after warmup=" << final.totalAllocations-initial.totalAllocations << '\n';
    if (final.totalAllocations != initial.totalAllocations || final.bytes != initial.bytes)
        throw std::runtime_error("Application storage grew after warmup");
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(1);
        scheduler();
        application(false);
        if (argc == 2 && std::string_view(argv[1]) == "--window") application(true);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
