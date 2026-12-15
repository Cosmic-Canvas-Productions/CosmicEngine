#include <Application/Application.hpp>
#include <Core/Playback.hpp>
#include <Core/Paths.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace cosmic;
using namespace std::chrono_literals;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void expectFailure(auto action, std::string_view reason) {
    try { action(); }
    catch (const std::exception& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::runtime_error("Expected application failure");
}

void logicalFrameTime() {
    using Clock = std::chrono::steady_clock;
    constexpr FrameSchedule schedule{{1000,3}};
    Application host({.mode = WindowMode::Offscreen, .schedule = schedule, .frameLimit = 3});
    FixedStepClock reference(schedule.simulation);
    Clock::time_point firstRender{}, beforeReset{};
    std::chrono::nanoseconds minimum{};
    uint64_t ticks{}, dropped{};
    ApplicationCallbacks game;
    game.frame.fixedUpdate = [&](const FixedTime& time) { check(time.tick == ++ticks,"Tick discontinuity"); };
    game.frame.update = [&](const FrameTime& frame) {
        // Bound time by the callbacks inside the frame. Never depend on a
        // particular timer resolution or an exact duration of a retry.
        if (frame.index == 1) check(frame.elapsed >= minimum,"Lost wall time across render attempts");
        if (frame.index == 2) check(frame.elapsed <= Clock::now()-beforeReset,"Reset retained recovery time");
        const auto batch = reference.advance(frame.elapsed);
        dropped += batch.dropped;
        check(ticks == reference.ticks() && frame.steps.count == batch.count && frame.steps.dropped == batch.dropped,
              "Wall-clock simulation ran more than once for one logical frame");
    };
    game.frame.render = [&](const FrameTime& frame) {
        if (frame.index == 2) return FrameResult::Complete;
        if (!frame.attempt) {
            firstRender = Clock::now();
            return FrameResult::Retry;
        }
        if (frame.attempt == 1) return FrameResult::Subframe;
        if (frame.index == 0) minimum = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-firstRender);
        else {
            beforeReset = Clock::now();
            host.resetElapsed();
        }
        return FrameResult::Complete;
    };
    const auto run = host.run(game);
    check(run.frames == 3 && run.retries == 2 && run.subframes == 2 &&
          run.fixedTicks == ticks && run.droppedTicks == dropped,"Incorrect wall-clock frame statistics");
}

void headless() {
    logicalFrameTime();
    {
        Application host({.mode=WindowMode::Offscreen,.frameLimit=8});
        ApplicationCallbacks callbacks;
        unsigned active{};
        callbacks.frame.begin=[&](const FrameTime& frame) {
            if (frame.index==0) host.control(SimulationCommand::Pause);
            if (frame.index==1) host.control(SimulationCommand::Step);
            if (frame.index<6) host.holdSimulation();
        };
        callbacks.frame.fixedUpdate=[&](const FixedTime& time) { check(time.tick==1 && !active++,"Bad queued step"); };
        callbacks.frame.render=[](const FrameTime& frame) {
            check(frame.held==(frame.index<6),"Incorrect suspension state");
            return frame.attempt ? FrameResult::Complete : FrameResult::Retry;
        };
        const auto run=host.run(callbacks);
        check(active==1 && run.heldFrames==6 && run.retries==8 && run.fixedTicks==1 && !run.droppedTicks,
              "Held frames counted submissions or lost a step");
    }
    {
        Application host({.mode=WindowMode::Offscreen,.schedule={{120,12,1}},.frameLimit=8});
        ApplicationCallbacks callbacks;
        callbacks.frame.begin=[&](const FrameTime& frame) {
            if (frame.index==0) {
                host.control(SimulationCommand::Pause);
                host.control(SimulationCommand::Step);
            } else if (frame.index<4) host.holdSimulation();
        };
        callbacks.frame.fixedUpdate=[&](const FixedTime& time) {
            check(time.tick==1,"Consumed input after the final tick");
            host.holdSimulation();
        };
        callbacks.frame.render=[](const FrameTime& frame) {
            check(frame.held==(frame.index<4),"The final held tick did not settle");
            return frame.attempt ? FrameResult::Complete : FrameResult::Retry;
        };
        const auto run=host.run(callbacks);
        check(run.frames==5 && run.heldFrames==4 && run.retries==5 && run.fixedTicks==1 && !run.droppedTicks,
              "Stopped while the final tick still had a pending level");
    }
    {
        Application host({.mode = WindowMode::Offscreen});
        host.log().write(Severity::Info,"app","Starting session");
        host.log().write(Severity::Error,"script","fault\r\n\t\x1b[2J\x7f \xce\xa9",
                         {1,8,9007199254741001ull,2201,LogPhase::FixedUpdate,true},true);
        std::ostringstream stream;
        host.reportDiagnostics(stream);
        check(stream.str() == "[1 app info] Starting session\n"
              "[2 script error generation=1 tick=8 object=9007199254741001 script=2201 phase=FixedUpdate failed] "
              "fault\\r\\n\\t\\x1b[2J\\x7f \xce\xa9...\n", "Lost metadata or printed script controls");
    }
    {
        Application host({.mode=WindowMode::Offscreen,.schedule={{120,12,53},4},.frameLimit=100});
        ApplicationCallbacks game;
        game.frame.fixedUpdate = [](const FixedTime&) {};
        game.frame.render = [](const FrameTime& frame) {
            if (frame.index == 13) {
                check(frame.steps.count == 1, "The last frame must contain one tick");
                if (!frame.attempt) return FrameResult::Retry;
                if (frame.attempt == 1) return FrameResult::Subframe;
            }
            return FrameResult::Complete;
        };
        auto stats = host.run(game);
        check(stats.frames == 14 && stats.retries == 1 && stats.subframes == 1 && stats.fixedTicks == 53 &&
              !stats.droppedTicks, "Recording finished before the final presentation");
    }
    constexpr std::string_view utf8 = "Project \xce\xa9/\xe6\x9c\x88\xf0\x9f\x8c\x99.scene.json";
    const auto path = pathFromUtf8(utf8);
    check(path == std::filesystem::path(u8"Project \u03a9/\u6708\U0001f319.scene.json") &&
          pathToUtf8(path) == utf8, "UTF-8 path changed across the application boundary");
    expectFailure([] { (void)pathFromUtf8(std::string_view("a\0b",3)); },"Embedded null");
    constexpr ApplicationConfig config{.mode = WindowMode::Offscreen, .schedule = {{120,12},4}, .frameLimit = 5};
    {
        Application host(config);
        check(!host.window() && !SDL_WasInit(SDL_INIT_VIDEO),"Offscreen host started video");
        expectFailure([&] { Application duplicate(config); },"already active");
        unsigned starts{}, stops{}, ticks{}, updates{}, attempts{};
        ApplicationCallbacks callbacks;
        callbacks.start = [&] { ++starts; };
        callbacks.stop = [&] { ++stops; };
        callbacks.frame.fixedUpdate = [&](const FixedTime&) { ++ticks; };
        callbacks.frame.update = [&](const FrameTime&) { ++updates; };
        callbacks.frame.render = [&](const FrameTime& frame) {
            ++attempts;
            if (frame.attempt == 0) return FrameResult::Retry;
            if (frame.attempt == 1) return FrameResult::Subframe;
            return FrameResult::Complete;
        };
        auto initial = host.memory();
        const auto run = host.run(callbacks);
        check(run.frames == 5 && run.retries == 5 && run.subframes == 5 && run.fixedTicks == 20,
              "Incorrect run statistics");
        check(starts == 1 && stops == 1 && ticks == 20 && updates == 5 && attempts == 15, "Incorrect dispatch");
        check(initial.totalAllocations == host.memory().totalAllocations, "Unexpected per-frame application allocations");
        expectFailure([&] { host.run(callbacks); },"only once");
    }
    for (unsigned i = 0; i < 32; ++i) {
        Application host(config);
        ApplicationCallbacks callbacks;
        unsigned stops{};
        callbacks.start = [&] { if (i%2) throw std::runtime_error("startup failure"); };
        callbacks.stop = [&] { ++stops; throw std::runtime_error("stop failure"); };
        callbacks.frame.render = [](const auto&) -> FrameResult { throw std::runtime_error("frame failure"); };
        expectFailure([&] { host.run(callbacks); }, i%2 ? "startup failure" : "frame failure");
        check(stops == (i%2 ? 0u : 1u), "Wrong shutdown count after failure");
        check(host.log().read().records.back().severity == Severity::Error, "Missing error diagnostic");
    }
    {
        Application host({.mode = WindowMode::Offscreen, .stallTimeout = 1ms});
        ApplicationCallbacks callbacks;
        callbacks.frame.render = [](const auto&) { return FrameResult::Retry; };
        expectFailure([&] { host.run(callbacks); },"Timed out");
    }
    {
        Application host(config);
        ApplicationCallbacks callbacks;
        auto client = host.enablePlayback();
        auto pending = client->request(PlaybackAction::Inspect);
        callbacks.start = [&] { host.requestExit(); };
        callbacks.stop = [&] {
            check(pending.wait_for(0s) == std::future_status::ready && pending.get().status == PlaybackStatus::Closed,
                  "Pending tool request blocked shutdown");
        };
        callbacks.frame.render = [](const auto&) -> FrameResult { throw std::runtime_error("Frame after exit"); };
        check(!host.run(callbacks).frames,"Exit during startup did not cancel execution");
    }
    // A real SDL initialization failure must release the process reservation.
    check(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER,"invalid-driver",SDL_HINT_OVERRIDE),
          "Unable to disable video for headless checks");
    bool failed{};
    try { Application window({.mode = WindowMode::Hidden}); }
    catch (const std::runtime_error&) { failed = true; }
    check(failed,"Video started with an invalid driver");
    Application restored(config);
    check(!restored.window() && !SDL_WasInit(SDL_INIT_VIDEO),"Failed startup leaked video");
}

void pushWindow(SDL_WindowID window, SDL_EventType type) {
    SDL_Event event{};
    event.window.type = type;
    event.window.windowID = window;
    check(SDL_PushEvent(&event),"Couldn't enqueue window event");
}

void pushKey(SDL_WindowID window, SDL_Scancode code, bool down, bool repeat = false) {
    SDL_Event event{};
    event.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.windowID = window;
    event.key.scancode = code;
    event.key.down = down;
    event.key.repeat = repeat;
    check(SDL_PushEvent(&event),"Couldn't enqueue keyboard event");
}

void windowEvents() {
    constexpr ApplicationConfig config{.width = 320, .height = 180, .mode = WindowMode::Hidden, .frameLimit = 5,
                                       .stallTimeout = 500ms};
    {
        Application host(config);
        const auto id = SDL_GetWindowID(host.window());
        check(id != 0,"No window ID");
        const auto& keys = host.keyboard();
        constexpr KeyAxis movement{{SDL_SCANCODE_A,SDL_SCANCODE_LEFT},{SDL_SCANCODE_D,SDL_SCANCODE_RIGHT}};
        ApplicationCallbacks callbacks;
        int inputs{}, resizes{}, ticks{};
        callbacks.start = [&] {
            pushWindow(id,SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);
            pushWindow(id,SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);
            pushKey(id,SDL_SCANCODE_RIGHT,true);
            pushKey(id,SDL_SCANCODE_RIGHT,true,true);
            pushKey(id,SDL_SCANCODE_W,true);
            pushKey(id,SDL_SCANCODE_W,false);
        };
        callbacks.input = [&](const SDL_Event& event) {
            if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) ++inputs;
        };
        callbacks.frame.update = [&](const FrameTime& frame) {
            ++ticks;
            switch (frame.index) {
            case 0:
                check(resizes == 1 && inputs == 3 && keys.axis(movement) == 1, "Resize, repeat or alternate key");
                check(keys.pressed(SDL_SCANCODE_W) && keys.released(SDL_SCANCODE_W) && !keys.held({SDL_SCANCODE_W}),
                      "Fast tap lost between frames");
                break;
            case 1:
                check(inputs == 4 && keys.pressed(SDL_SCANCODE_A) && keys.axis(movement) == 0, "Deferred input lost");
                pushWindow(id,SDL_EVENT_WINDOW_FOCUS_LOST);
                break;
            case 2:
                check(keys.released(SDL_SCANCODE_A) && !keys.held(movement.positive), "Focus loss left a stuck key");
                pushWindow(id,SDL_EVENT_WINDOW_MINIMIZED);
                pushWindow(id,SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED);
                break;
            case 3:
                check(resizes == 3 && !keys.released(SDL_SCANCODE_A), "Minimized host advanced or lost restore");
                pushWindow(id,SDL_EVENT_WINDOW_FOCUS_GAINED);
                pushKey(id,SDL_SCANCODE_D,true);
                pushKey(id,SDL_SCANCODE_D,false);
                break;
            case 4:
                check(keys.released(SDL_SCANCODE_D) && keys.pressed(SDL_SCANCODE_D), "Post-restore input failed");
                break;
            }
        };
        callbacks.resize = [&] {
            if (++resizes == 2) pushWindow(id,SDL_EVENT_WINDOW_RESTORED);
        };
        callbacks.frame.render = [&](const FrameTime& frame) {
            if (!frame.index && !frame.attempt) {
                pushKey(id,SDL_SCANCODE_A,true);
                return FrameResult::Retry;
            }
            if (!frame.index) check(inputs == 3 && keys.axis(movement) == 1,"Input changed during retry");
            return FrameResult::Complete;
        };
        const auto run = host.run(callbacks);
        check(run.frames == 5 && ticks == 5 && run.retries == 1 && !run.droppedEvents, "Window lifecycle failure");
    }
    check(!SDL_WasInit(SDL_INIT_VIDEO),"Video leaked between sessions");
    {
        Application host(config);
        ApplicationCallbacks callbacks;
        callbacks.start = [&] { pushWindow(SDL_GetWindowID(host.window()),SDL_EVENT_WINDOW_CLOSE_REQUESTED); };
        callbacks.frame.render = [](const auto&) { return FrameResult::Complete; };
        expectFailure([&] { host.run(callbacks); },"interrupted");
    }
    check(!SDL_WasInit(SDL_INIT_VIDEO),"Interrupted session leaked video");
    {
        Application host(config);
        const auto id = SDL_GetWindowID(host.window());
        ApplicationCallbacks callbacks;
        callbacks.start = [&] {
            pushKey(id,SDL_SCANCODE_W,true);
            for (int i = 0; i < 4096; ++i) pushKey(id,SDL_SCANCODE_A,i%2 == 0);
        };
        callbacks.frame.render = [&](const auto&) {
            check(!host.keyboard().held({SDL_SCANCODE_W,SDL_SCANCODE_A}),"Overflow left a stuck key");
            return FrameResult::Complete;
        };
        const auto stats = host.run(callbacks);
        check(stats.droppedEvents == 4096 && host.log().read().records.size() >= 3, "Missing overflow evidence");
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--window") windowEvents();
        else headless();
        std::cout << "Application lifecycle checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
