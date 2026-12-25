#include "Application.hpp"
#include <Platform/SDLPlatform.hpp>

#include <optional>
#include <ostream>
#include <stdexcept>

namespace cosmic {

Application::Application(ApplicationConfig config)
    : diagnostics(256,&storage), scheduler(config.schedule),
      platform(std::make_unique<Platform>(config,&storage)) {
    if ((config.gamepad || config.allGamepads) && config.mode != WindowMode::Offscreen && !platform->gamepads)
        diagnostics.write(Severity::Warning,"input","Gamepad subsystem unavailable. Keyboard and mouse still active");
}

Application::~Application() = default;

SDL_Window* Application::window() const noexcept { return platform->window; }
bool Application::focused() const noexcept { return platform->focused && !platform->minimized; }

void Application::resetElapsed() noexcept { last = Clock::now(); }

std::shared_ptr<Playback> Application::enablePlayback() {
    if (used) throw std::logic_error("Enable playback before starting the application");
    return scheduler.enablePlayback();
}

void Application::control(SimulationCommand command) {
    const bool wasPaused = simulation().paused();
    scheduler.control(command);
    if (wasPaused != simulation().paused() || command == SimulationCommand::Reset) resetElapsed();
}

RunStats Application::run(const ApplicationCallbacks& callbacks) {
    if (used) throw std::logic_error("An application session may run only once");
    if (!callbacks.frame.render) throw std::invalid_argument("Application requires a render callback");
    used = true;
    diagnostics.write(Severity::Info,"app","Starting session");
    RunStats result;
    bool started = false;
    try {
        if (callbacks.start) callbacks.start();
        started = true;
        if (!exiting) {
            platform->show();
            result = drive(callbacks);
        }
    } catch (...) {
        scheduler.closePlayback();
        diagnostics.write(Severity::Error,"app",started ? "Application frame failed" : "Application startup failed");
        if (started && callbacks.stop) {
            // Preserve the first failure if teardown also fails.
            try { callbacks.stop(); }
            catch (...) { diagnostics.write(Severity::Error,"app","Secondary shutdown failure"); }
        }
        throw;
    }
    scheduler.closePlayback();
    try {
        if (callbacks.stop) callbacks.stop();
    } catch (...) {
        diagnostics.write(Severity::Error,"app","Shutdown failed");
        throw;
    }
    diagnostics.write(Severity::Info,"app","Session stopped");
    return result;
}

RunStats Application::drive(const ApplicationCallbacks& callbacks) {
    RunStats stats;
    auto& host = *platform;
    const bool automated = host.mode != WindowMode::Interactive;
    // Borrow callbacks instead of copying mutable game state. Only the
    // fixed update consumes latched input, never a render or retry.
    FrameCallbacks connected;
    const bool mapped = callbacks.controls && callbacks.frame.fixedUpdate;
    if (mapped) {
        if (callbacks.frame.begin) connected.begin = std::cref(callbacks.frame.begin);
        if (callbacks.frame.update) connected.update = std::cref(callbacks.frame.update);
        if (callbacks.frame.render) connected.render = std::cref(callbacks.frame.render);
        connected.fixedUpdate = [&](const FixedTime& time) {
            callbacks.controls->advance();
            callbacks.frame.fixedUpdate(time);
        };
    }
    std::optional<Clock::time_point> stalled;
    auto checkStall = [&] {
        if (!automated) return;
        const auto now = Clock::now();
        if (!stalled) stalled = now;
        else if (now-*stalled >= host.timeout)
            throw std::runtime_error("Timed out waiting for a presentable surface");
    };
    resetElapsed();
    while (!exiting && (!host.limit || stats.frames < host.limit)) {
        const auto events = host.poll();
        if (events.close) {
            if (automated) throw std::runtime_error("Automated run interrupted");
            if (!callbacks.canClose || callbacks.canClose()) break;
            resetElapsed();
        }
        if (events.dropped) {
            stats.droppedEvents += events.dropped;
            diagnostics.write(Severity::Warning,"input","Input buffer full, cleared held keys and pending events");
        }
        if (events.resized && callbacks.resize) callbacks.resize();
        if (host.minimized) {
            checkStall();
            host.wait();
            resetElapsed();
            continue;
        }
        if (events.suspended) resetElapsed();
        const bool fresh = !scheduler.pending();
        std::chrono::nanoseconds elapsed{};
        if (fresh) {
            keys.beginFrame();
            if (host.clearKeys) {
                keys.clear();
                if (mapped) callbacks.controls->cancel();
                if (callbacks.cancelInput) callbacks.cancelInput();
                host.clearKeys = false;
            }
            for (const auto& event : host.input) {
                if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) keys.apply(event.key);
                if (mapped && (!callbacks.capture || !callbacks.capture(event))) callbacks.controls->apply(event);
                if (callbacks.input) callbacks.input(event);
                if (exiting) break;
            }
            host.input.clear();
            host.text.clear();
            // Sample once per logical frame. A retry or exposure slice
            // must neither replay a tick nor silently erase real time.
            // Explicit resets (e.g. device restart) still move the anchor.
            const auto now = Clock::now();
            elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now-last);
            last = now;
        }
        if (exiting) break;

        const auto result = scheduler.advance(elapsed,mapped ? connected : callbacks.frame);
        if (fresh) {
            const auto steps = scheduler.lastSteps();
            if (!steps.count && scheduler.simulation().paused()) {
                if (mapped) callbacks.controls->discardPulses();
                if (callbacks.discardPulses) callbacks.discardPulses();
            }
            stats.fixedTicks += steps.count;
            if (scheduler.held()) ++stats.heldFrames;
            if (steps.dropped) {
                stats.droppedTicks += steps.dropped;
                diagnostics.write(Severity::Warning,"clock","Simulation catch-up limit exceeded");
            }
        }
        if (result == FrameResult::Retry) {
            ++stats.retries;
            checkStall();
            host.delayRetry();
            continue;
        }
        stalled.reset();
        if (result == FrameResult::Subframe) ++stats.subframes;
        else {
            ++stats.frames;
            // The final recorded input can request a level change. Keep
            // pumping and presenting until the owner settles that tick.
            if (scheduler.atTickLimit() && !scheduler.held()) break;
        }
    }
    return stats;
}

void Application::report(std::ostream& output, const RunStats& stats) const {
    const auto allocations = memory();
    output << "Application frames=" << stats.frames << " retries=" << stats.retries
           << " subframes=" << stats.subframes << " fixedTicks=" << stats.fixedTicks
           << " droppedTicks=" << stats.droppedTicks << " droppedEvents=" << stats.droppedEvents;
    if (stats.heldFrames) output << " heldFrames=" << stats.heldFrames;
    output << "\nApplication PMR bytes=" << allocations.bytes << " peakBytes=" << allocations.peakBytes
           << " allocations=" << allocations.totalAllocations << " failures=" << allocations.failures << '\n';
    reportDiagnostics(output);
}

namespace {
const char* phaseName(LogPhase phase) noexcept {
    switch (phase) {
    case LogPhase::Bind: return "Bind";
    case LogPhase::Start: return "Start";
    case LogPhase::Ready: return "Ready";
    case LogPhase::FixedUpdate: return "FixedUpdate";
    case LogPhase::Stop: return "Stop";
    case LogPhase::Dispose: return "Dispose";
    case LogPhase::Commit: return "Commit";
    case LogPhase::Physics: return "Physics";
    case LogPhase::AfterPhysics: return "AfterPhysics";
    case LogPhase::GameUI: return "GameUI";
    default: return "None";
    }
}

// Keep one physical line per record. Scripts can supply control codes,
// newlines and tabs in their own messages or in exception descriptions.
void writeText(std::ostream& output, std::string_view text) {
    constexpr char digits[] = "0123456789abcdef";
    size_t start{};
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 32 && c != 127) continue;
        output << text.substr(start,i-start);
        if (c == '\r') output << "\\r";
        else if (c == '\n') output << "\\n";
        else if (c == '\t') output << "\\t";
        else output << "\\x" << digits[c>>4] << digits[c&15];
        start = i+1;
    }
    output << text.substr(start);
}
} // namespace

void Application::reportDiagnostics(std::ostream& output) const {
    reportDiagnostics(output,diagnostics);
}

void Application::reportDiagnostics(std::ostream& output,const DiagnosticLog& journal) {
    const auto snapshot = journal.read();
    if (snapshot.missed) output << "Earlier diagnostics overwritten=" << snapshot.missed << '\n';
    for (const auto& entry : snapshot.records) {
        const char* level = entry.severity == Severity::Error ? "error" :
                            entry.severity == Severity::Warning ? "warning" : "info";
        output << '[' << entry.sequence << ' ';
        writeText(output,entry.category());
        output << ' ' << level;
        const auto& source = entry.source;
        if (source.phase != LogPhase::None) {
            output << " generation=" << source.generation << " tick=" << source.tick
                   << " object=" << source.object << " script=" << source.script
                   << " phase=" << phaseName(source.phase);
            if (source.failed) output << " failed";
        }
        output << "] ";
        writeText(output,entry.message());
        output << (entry.truncated ? "..." : "") << '\n';
    }
}

} // namespace cosmic
