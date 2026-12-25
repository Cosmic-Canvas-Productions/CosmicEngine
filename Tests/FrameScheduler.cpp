#include <Core/FrameScheduler.hpp>
#include <Core/Playback.hpp>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace cosmic;
using namespace std::chrono_literals;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void rejects(auto operation) {
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("Invalid phase transition accepted");
}

void repeatRender() {
    FrameScheduler loop({{120,12},4});
    uint64_t ticks{};
    std::string calls;
    FrameCallbacks game;
    game.begin = [&](const FrameTime& frame) {
        check(!frame.attempt && ticks == 4*frame.index, "Replayed frame input");
        calls += 'b';
    };
    game.fixedUpdate = [&](const FixedTime& time) {
        check(time.tick == ++ticks && time.deltaSeconds == 1./120, "Incorrect tick sequence");
        check(loop.simulation().ticks() == ticks && loop.simulation().seconds() == time.seconds,
              "Callback observed ticks scheduled for later");
        calls += 'f';
    };
    game.update = [&](const FrameTime& frame) {
        check(ticks == 4*(frame.index+1) && frame.steps.count == 4, "Update before fixed simulation");
        calls += 'u';
    };
    game.render = [&](const FrameTime& frame) {
        check(frame.elapsed == 1ms && frame.alpha == 0, "Retry changed frame time");
        check(ticks == 4*(frame.index+1), "Repeated simulation during retry");
        calls += 'r';
        if (frame.attempt < 2) return FrameResult::Retry;
        if (frame.attempt < 4) return FrameResult::Subframe;
        return FrameResult::Complete;
    };
    for (uint64_t i = 0; i < 1000; ++i) {
        check(loop.advance(1ms,game) == FrameResult::Retry && loop.pending(), "Missing retry");
        rejects([&] { loop.control(SimulationCommand::Reset); });
        check(loop.advance(10s,game) == FrameResult::Retry && loop.completed() == i, "Lost frame on retry");
        check(loop.advance(50ms,game) == FrameResult::Subframe && loop.completed() == i, "Subframe counted as frame");
        check(loop.advance(0ns,game) == FrameResult::Subframe && loop.pending(), "Subframe was dropped");
        check(loop.advance(1h,game) == FrameResult::Complete && !loop.pending(), "Never completed");
        check(calls == "bffffurrrrr", "Incorrect frame phase order");
        calls.clear();
    }
    check(loop.completed() == 1000 && loop.simulation().ticks() == 4000, "Render attempts changed game time");
}

void controls() {
    FrameScheduler loop({{120,12}});
    FrameCallbacks game;
    unsigned ticks{};
    game.fixedUpdate = [&](const FixedTime& t) {
        rejects([&] { loop.control(SimulationCommand::Pause); });
        check(t.tick == ++ticks, "Tick ID changed");
    };
    game.render = [](const auto&) { return FrameResult::Complete; };
    auto advance = [&](auto elapsed) { check(loop.advance(elapsed,game) == FrameResult::Complete,"Lost frame"); };
    rejects([&] { loop.control(SimulationCommand::Step); });
    advance(5ms);
    game.begin = [&](const auto&) {
        rejects([&] { advance(0ns); });
        loop.control(SimulationCommand::Pause);
    };
    advance(10s);
    game.begin = {};
    loop.control(SimulationCommand::Step);
    rejects([&] { loop.control(SimulationCommand::Step); });
    advance(0ns);
    advance(10s);
    check(ticks == 1 && loop.simulation().paused(), "Single step escaped pause");
    loop.control(SimulationCommand::Resume);
    advance(20ms);
    check(ticks == 4, "Resume phase mismatch");
    loop.control(SimulationCommand::Pause);
    loop.control(SimulationCommand::Step);
    loop.control(SimulationCommand::Reset);
    advance(1s);
    check(!loop.simulation().ticks() && ticks == 4 && loop.completed() == 6, "Reset advanced or renumbered frames");
    game.begin = [&](const auto&) { loop.control(SimulationCommand::Resume); };
    advance(2s);
    check(ticks == 4, "Resume applied an interval spent paused");
    game.begin = {};
    advance(1ms);
    game.begin = [&](const auto&) { loop.control(SimulationCommand::Reset); };
    advance(2s);
    check(ticks == 4 && loop.simulation().alpha() == 0, "Reset kept time from the previous world");
}

void tickLimits() {
    for (uint32_t batch : {0u,4u}) {
        for (uint64_t total = 1; total <= 64; ++total) {
        FrameScheduler loop({{120,12,total},batch});
            uint64_t simulated = 0;
            FrameCallbacks game;
            game.fixedUpdate = [&](const FixedTime& time) {
                check(time.tick == ++simulated && time.tick <= total, "Simulation overshot the recording");
            };
            game.render = [&](const FrameTime& frame) {
                if (simulated == total && !frame.attempt) return FrameResult::Retry;
                return FrameResult::Complete;
            };
            while (!loop.atTickLimit()) (void)loop.advance(34ms,game);
            check(simulated == total && loop.pending(), "Recording ended before the last render");
            auto last = loop.lastSteps();
            check(!last.dropped && last.count && loop.advance(0ms,game) == FrameResult::Complete &&
                  loop.lastSteps().count == last.count, "Last batch changed on retry");
            (void)loop.advance(10s,game);
            check(!loop.lastSteps().count && simulated == total, "Tick limit released on its own");
            (void)loop.advance(0ms,game);
            loop.control(SimulationCommand::Pause);
            rejects([&] { loop.control(SimulationCommand::Step); });
            loop.control(SimulationCommand::Reset);
            simulated = 0;
            loop.control(SimulationCommand::Step);
            (void)loop.advance(0ms,game);
            check(simulated == 1, "Reset kept exhausted recording state");
        }
    }
}

void slowFrames() {
    // All consumers advance exactly once per committed tick. A held or
    // retried render is never permission to consume the next sample.
    for (uint32_t limit:{1u,3u,12u,120u}) {
        FrameScheduler clock({{120,limit,241}});
        uint64_t processed{},digest{},dropped{};
        bool waiting=false,retried=false;
        FrameCallbacks game;
        game.begin=[&](const FrameTime&) { if (waiting) clock.holdSimulation(); };
        game.fixedUpdate=[&](const FixedTime& time) {
            check(time.tick==++processed,"A slow frame double-consumed or skipped input");
            digest=digest*131+time.tick;
            if (processed==121) {
                waiting=true;
                clock.holdSimulation();
            }
        };
        game.render=[&](const FrameTime& frame) {
            check(frame.steps.count<=limit,"A stalled frame exceeded its catch-up bound");
            if (waiting && !retried) {
                retried=true;
                return FrameResult::Retry;
            }
            return FrameResult::Complete;
        };
        while (!clock.atTickLimit()) {
            auto result=clock.advance(1s,game);
            dropped+=clock.lastSteps().dropped;
            if (result==FrameResult::Retry) {
                check(clock.advance(30s,game)==FrameResult::Complete && processed==121,"Retry consumed time");
                check(clock.advance(1h,game)==FrameResult::Complete && !clock.lastSteps().count &&
                      !clock.lastSteps().dropped && processed==121,"Hold consumed time");
                waiting=false;
            }
        }
        uint64_t expected{};
        for (uint64_t i=1;i<=241;i++) expected=expected*131+i;
        check(retried && processed==241 && digest==expected,"Clock and fixed input drifted");
        check((limit==120)==(dropped==0),"Lost catch-up diagnostics");
    }
}

void holds() {
    // At 100 Hz this frame would schedule nine updates. Hold on the
    // second one, with half a tick already in the accumulator.
    FrameScheduler loop({{100,12}});
    auto playback=loop.enablePlayback();
    FrameCallbacks game;
    bool wait=false;
    uint64_t calls{}, draws{};
    game.begin=[&](const FrameTime&) { if (wait) loop.holdSimulation(); };
    game.fixedUpdate=[&](const FixedTime& step) {
        check(step.tick==++calls,"Skipped tick while holding");
        if (calls==2) loop.holdSimulation();
    };
    game.update=[&](const FrameTime&) { rejects([&]{ loop.holdSimulation(); }); };
    game.render=[&](const FrameTime& frame) {
        ++draws;
        rejects([&]{ loop.holdSimulation(); });
        if (frame.index==1) {
            check(frame.held && frame.steps.count==2 && !frame.steps.dropped &&
                  frame.alpha==0.5 && calls==2,"A retry changed a held batch");
            if (!frame.attempt) return FrameResult::Retry;
        }
        return FrameResult::Complete;
    };
    auto advance=[&](auto dt){check(loop.advance(dt,game)==FrameResult::Complete,"Lost real-time frame");};
    rejects([&]{ loop.holdSimulation(); });
    advance(5ms);
    check(loop.advance(90ms,game)==FrameResult::Retry,"Missing held retry");
    advance(1h);
    check(loop.simulation().ticks()==2 && !loop.simulation().paused(),"A loading barrier became a pause");
    wait=true;
    for (int i=0;i<120;++i) {
        advance(1s);
        check(!loop.lastSteps().count && !loop.lastSteps().dropped && loop.held(),"A held frame consumed time");
    }
    wait=false;
    advance(2s);
    check(calls==2 && !loop.held() && draws==124,"Catch-up after a held interval");
    advance(5ms);
    check(calls==3 && !loop.lastSteps().dropped,"Lost phase on resume");
    wait=true;
    loop.control(SimulationCommand::Pause);
    auto step=playback->request(PlaybackAction::Step);
    advance(100ms);
    check(step.get().status==PlaybackStatus::Invalid && calls==3,"Playback acknowledged an unexecuted tick");
    loop.control(SimulationCommand::Step);
    advance(1s);
    check(loop.stepPending() && calls==3,"Lost pending step during loading");
    wait=false;
    advance(1s);
    check(!loop.stepPending() && loop.simulation().paused() && calls==4,"Wrong number of single steps");
    loop.control(SimulationCommand::Resume);
    advance(20ms);
    check(calls==6,"Interactive play did not resume");

    // A scripted capture must always complete its prescribed batch.
    FrameScheduler scripted({{120,12},4});
    FrameCallbacks offline;
    offline.begin=[&](const FrameTime&){ rejects([&]{scripted.holdSimulation();}); };
    offline.fixedUpdate=[&](const FixedTime&){ rejects([&]{scripted.holdSimulation();}); };
    offline.render=[](const FrameTime&){ return FrameResult::Complete; };
    check(scripted.advance(10s,offline)==FrameResult::Complete && scripted.simulation().ticks()==4,
          "The loading barrier changed an offline recording");
}

void errors() {
    FrameScheduler loop;
    FrameCallbacks game;
    rejects([&] { (void)loop.advance(1s,game); });
    game.render = [](const auto&) { return FrameResult::Complete; };
    rejects([&] { (void)loop.advance(-1ns,game); });
    game.update = [](const auto&) { throw std::runtime_error("Game update failed"); };
    try {
        (void)loop.advance(10ms,game);
        throw std::logic_error("Failed update accepted");
    } catch (const std::runtime_error&) {}
    game.update = {};
    rejects([&] { (void)loop.advance(1s,game); });
    check(!loop.completed(), "Committed failed frame");
}
} // namespace

int main() {
    try {
        repeatRender();
        controls();
        tickLimits();
        holds();
        slowFrames();
        errors();
        std::cout << "1,000 repeated frames, 120 held frames, paused steps, phase guards and callback failure passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
