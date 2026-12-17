#include "FrameScheduler.hpp"
#include "Playback.hpp"
#include "Telemetry.hpp"

#include <stdexcept>
#include <utility>

namespace cosmic {

FrameScheduler::FrameScheduler(FrameSchedule schedule)
    : clock(schedule.simulation), scriptedTicks(schedule.scriptedTicks) {}

FrameScheduler::~FrameScheduler() { closePlayback(); }

std::shared_ptr<Playback> FrameScheduler::enablePlayback() {
    if (phase != Phase::Idle || completed() || pending())
        throw std::logic_error("Enable playback before starting the frame loop");
    if (!playback) playback = std::shared_ptr<Playback>(new Playback);
    return playback;
}

void FrameScheduler::closePlayback() {
    if (playback) playback->close(phase == Phase::Failed);
    playback.reset();
}

void FrameScheduler::control(SimulationCommand command) {
    if (pending() || (phase != Phase::Idle && phase != Phase::Begin))
        throw std::logic_error("Simulation commands require a frame boundary");
    const bool wasPaused = clock.paused();
    switch (command) {
    case SimulationCommand::Pause:
        clock.setPaused(true);
        break;
    case SimulationCommand::Resume:
        clock.setPaused(false);
        stepRequested = false;
        break;
    case SimulationCommand::Step:
        if (atTickLimit()) throw std::logic_error("The simulation reached its tick limit");
        if (!clock.paused() || stepRequested)
            throw std::logic_error("Single stepping requires a paused simulation with no step pending");
        stepRequested = true;
        break;
    case SimulationCommand::Reset:
        clock.reset();
        stepRequested = false;
        if (phase == Phase::Begin) discardElapsed = true;
        break;
    default:
        throw std::invalid_argument("Unknown simulation command");
    }
    if (wasPaused != clock.paused() || command == SimulationCommand::Reset || command == SimulationCommand::Step)
        ++controlRevision;
}

void FrameScheduler::holdSimulation() {
    if (scriptedTicks || (phase!=Phase::Begin && phase!=Phase::Fixed))
        throw std::logic_error("A simulation hold requires a real-time frame boundary or fixed update");
    frame.held=true;
}

FrameResult FrameScheduler::advance(std::chrono::nanoseconds elapsed, const FrameCallbacks& callbacks) {
    if (phase != Phase::Idle) throw std::logic_error("Frame scheduler is busy or failed");
    if (elapsed.count() < 0 || !callbacks.render) throw std::invalid_argument("Invalid frame interval or render callback");
    auto context = trace::current();
    // Managed level play can nest a single-tick scheduler inside the
    // application clock. Keep the enclosing frame and count its work once.
    const bool outer = !context.ids.frame;
    if (outer) context.ids.frame = frame.index + 1;
    context.ids.tick = clock.ticks();
    trace::Binding bind(context);
    trace::Span attempt(trace::Kind::Frame,frame.attempt,{},outer);
    try {
        if (!pending()) {
            phase = Phase::Begin;
            discardElapsed = clock.paused() || frame.held;
            frame = {frame.index,elapsed,{},clock.alpha()};
            if (callbacks.begin) callbacks.begin(frame);
            if (playback) playback->begin(*this,bool(callbacks.fixedUpdate));
            phase = Phase::Processing;
            if (callbacks.fixedUpdate && !frame.held) {
                // Plan the batch without exposing future ticks to scripts.
                // Resuming or replacing the world drops the previous interval.
                auto planned = clock;
                if (std::exchange(stepRequested,false)) frame.steps = planned.step();
                else if (scriptedTicks) frame.steps = planned.advanceTicks(scriptedTicks);
                else if (!discardElapsed) frame.steps = planned.advance(elapsed);
                phase = Phase::Fixed;
                for (uint32_t i = 0; i < frame.steps.count; ++i) {
                    if (clock.paused()) (void)clock.step();
                    else (void)clock.advanceTicks(1);
                    context.ids.tick = clock.ticks();
                    trace::Binding fixedContext(context);
                    trace::Span step(trace::Kind::Fixed,0,{},outer);
                    callbacks.fixedUpdate({clock.ticks(),clock.seconds(),clock.stepSeconds()});
                    if (frame.held) {
                        // Only the prefix through this tick was simulated.
                        // Preserve the fractional phase from before the hold.
                        frame.steps.count=i+1;
                        break;
                    }
                }
                phase = Phase::Processing;
                if (!frame.held) clock = planned;
            } else if (stepRequested && !callbacks.fixedUpdate) {
                throw std::logic_error("Single stepping requires a fixed update");
            }
            frame.alpha = clock.alpha();
            if (callbacks.update) {
                trace::Binding updated(context);
                callbacks.update(frame);
            }
        }
        phase = Phase::Processing;
        const auto result = [&] {
            trace::Binding renderContext(context);
            trace::Span render(trace::Kind::Render,frame.attempt,{},outer);
            return callbacks.render(frame);
        }();
        switch (result) {
        case FrameResult::Complete:
            attempt.finishFrame(clock.ticks());
            ++frame.index;
            frame.attempt = 0;
            if (playback) playback->complete(*this);
            break;
        case FrameResult::Retry:
        case FrameResult::Subframe:
            attempt.finishFrame(clock.ticks(),result==FrameResult::Retry ? "retry" : "subframe");
            ++frame.attempt;
            break;
        default:
            throw std::logic_error("Invalid render result");
        }
        phase = Phase::Idle;
        return result;
    } catch (...) {
        attempt.finishFrame(clock.ticks());
        phase = Phase::Failed;
        closePlayback();
        throw;
    }
}

} // namespace cosmic
