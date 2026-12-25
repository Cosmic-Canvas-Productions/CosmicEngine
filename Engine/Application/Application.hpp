#pragma once

#include <Core/Diagnostics.hpp>
#include <Core/FrameScheduler.hpp>
#include <Platform/Controls.hpp>
#include <Platform/Input.hpp>

#include <iosfwd>
#include <memory>

struct SDL_Window;

namespace cosmic {

enum class WindowMode { Interactive, Hidden, Offscreen };

struct ApplicationConfig {
    const char* title = "Cosmic";
    int width = 1280, height = 720;
    WindowMode mode = WindowMode::Interactive;
    bool highPixelDensity{};
    FrameSchedule schedule{};
    uint64_t frameLimit{}; // Zero means run until exit is requested.
    std::chrono::milliseconds stallTimeout{30'000}; // Automated hosts only.
    bool gamepad{}; // Optional, first connected SDL gamepad for this window.
    bool allGamepads{}; // Pass all gamepad events to a client owning the device handles.
    bool textInput{}; // Copy committed SDL text until the next event delivery.
};

struct ApplicationCallbacks {
    std::function<void()> start;
    std::function<void()> stop; // Called once after successful start, including on failure.
    std::function<bool()> canClose;
    std::function<void()> resize;
    // Main-window keyboard, mouse and optional gamepad events. Keys exclude repeats. Delivered
    // in order, at the next logical frame boundary, before FrameCallbacks::begin.
    std::function<void(const SDL_Event&)> input;
    FrameCallbacks frame;
    // Borrowed for run(). All systems see one immutable value from
    // Controls::current() throughout a single fixed update.
    Controls* controls{};
    // Give UI a chance to consume pointer input before the physical map.
    // The raw observer above still sees the event exactly once.
    std::function<bool(const SDL_Event&)> capture;
    std::function<void()> cancelInput; // Focus loss, minimization or a dropped input queue.
    std::function<void()> discardPulses; // Paused frame without a simulation step.
};

struct RunStats {
    uint64_t frames{}, retries{}, subframes{}, fixedTicks{}, droppedTicks{}, droppedEvents{}, heldFrames{};
};

// Process-level owner of the SDL session and optional primary window. Create
// on the main thread, before the renderer. Keep render resources in a shorter
// scope so the native window survives every device, including restarts.
class Application final {
public:
    explicit Application(ApplicationConfig config);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    SDL_Window* window() const noexcept;
    bool focused() const noexcept;
    const Keyboard& keyboard() const noexcept { return keys; }
    const FixedStepClock& simulation() const noexcept { return scheduler.simulation(); }
    uint64_t completed() const noexcept { return scheduler.completed(); }
    bool stepPending() const noexcept { return scheduler.stepPending(); }
    void control(SimulationCommand command);
    // Keep input, rendering and close events responsive during loading.
    // Reassert each real-time frame until the owner can resume simulation.
    void holdSimulation() { scheduler.holdSimulation(); }
    std::shared_ptr<Playback> enablePlayback();
    void resetElapsed() noexcept; // Exclude blocking operations such as modal dialogs.
    void requestExit() noexcept { exiting = true; }
    // A session runs once. Start and stop callbacks are optional for native
    // clients whose resources already have lexical C++ lifetimes.
    RunStats run(const ApplicationCallbacks& callbacks);
    DiagnosticLog& log() noexcept { return diagnostics; }
    AllocationStats memory() const { return storage.stats(); }
    void report(std::ostream& output, const RunStats& stats) const;
    void reportDiagnostics(std::ostream& output) const;
    static void reportDiagnostics(std::ostream& output,const DiagnosticLog& journal);
private:
    struct Platform;
    TrackingResource storage;
    DiagnosticLog diagnostics;
    FrameScheduler scheduler;
    Keyboard keys;
    std::unique_ptr<Platform> platform;
    using Clock = std::chrono::steady_clock;
    Clock::time_point last;
    bool exiting{}, used{};

    RunStats drive(const ApplicationCallbacks& callbacks);
};

} // namespace cosmic
