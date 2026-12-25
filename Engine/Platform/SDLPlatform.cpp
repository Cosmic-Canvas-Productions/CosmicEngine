#include "SDLPlatform.hpp"

#include <atomic>
#include <stdexcept>

namespace cosmic {
namespace {
// The SDL event queue is process-wide. Only one application may drain it.
std::atomic_flag active;
constexpr size_t maxBufferedEvents = 4096;
}

Application::Platform::Platform(const ApplicationConfig& config, std::pmr::memory_resource* memory)
    : mode(config.mode), limit(config.frameLimit), timeout(config.stallTimeout), input(0,memory),
      text(memory), allGamepads(config.allGamepads), textInput(config.textInput) {
    if (mode != WindowMode::Offscreen && mode != WindowMode::Hidden && mode != WindowMode::Interactive)
        throw std::invalid_argument("Unknown application window mode");
    if (timeout.count() <= 0 || (mode != WindowMode::Offscreen &&
        (!config.title || config.width <= 0 || config.height <= 0)))
        throw std::invalid_argument("Invalid application window dimensions, title or timeout");
    if (active.test_and_set()) throw std::logic_error("A Cosmic application is already active");
    try {
        ownsSDL = !SDL_WasInit(0);
        if (!SDL_Init(mode == WindowMode::Offscreen ? 0u : SDL_INIT_VIDEO))
            throw std::runtime_error(SDL_GetError());
        initialized = true;
        if (mode == WindowMode::Offscreen) return;
        auto flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN;
        if (config.highPixelDensity) flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
        window = SDL_CreateWindow(config.title,config.width,config.height,flags);
        if (!window) throw std::runtime_error(SDL_GetError());
        input.reserve(64);
        if (textInput && !SDL_StartTextInput(window)) throw std::runtime_error(SDL_GetError());
        if (config.gamepad || allGamepads) {
            gamepads = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
            if (gamepads && !allGamepads) chooseController();
        }
    } catch (...) {
        release();
        throw;
    }
}

Application::Platform::~Platform() { release(); }

void Application::Platform::chooseController() noexcept {
    if (controller || !gamepads) return;
    int count = 0;
    auto* pads = SDL_GetGamepads(&count);
    for (int i = 0; pads && i < count; ++i) {
        controller = SDL_OpenGamepad(pads[i]);
        if (controller) {
            controllerId = pads[i];
            break;
        }
    }
    SDL_free(pads);
}

void Application::Platform::releaseController() noexcept {
    if (controller) SDL_CloseGamepad(controller);
    controller = nullptr;
    controllerId = 0;
}

void Application::Platform::release() noexcept {
    releaseController();
    if (gamepads) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    if (window) SDL_DestroyWindow(window);
    if (ownsSDL) SDL_Quit();
    else if (initialized && mode != WindowMode::Offscreen) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    active.clear();
}

void Application::Platform::show() {
    if (mode == WindowMode::Interactive && !SDL_ShowWindow(window))
        throw std::runtime_error(SDL_GetError());
}

void Application::Platform::discardInput() noexcept {
    input.clear();
    text.clear();
    clearKeys = true;
    if (SDL_GetWindowRelativeMouseMode(window)) SDL_SetWindowRelativeMouseMode(window,false);
}

Application::Platform::Events Application::Platform::poll() {
    Events events;
    if (!window) return events;
    SDL_Event event{};
    bool changedState = false;
    const auto queue = [&] {
        if (minimized) return;
        if (input.size() == maxBufferedEvents) {
            // A prolonged unavailable surface must not exhaust memory or
            // lose only the release half of any gesture.
            events.dropped += input.size();
            discardInput();
        }
        if (event.type==SDL_EVENT_TEXT_INPUT) {
            if (!event.text.text) return;
            const auto length=SDL_strnlen(event.text.text,16385);
            if (!length || length>16384) return;
            auto copy=std::make_unique<char[]>(length+1);
            SDL_memcpy(copy.get(),event.text.text,length+1);
            event.text.text=copy.get();
            text.push_back(std::move(copy));
        }
        input.push_back(event);
    };
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            events.close = true;
            continue;
        }
        // Controller events have no window ID. Clients can opt into device
        // ownership. The original single-controller adapter stays available.
        if (gamepads) {
            if (allGamepads && event.type>=SDL_EVENT_GAMEPAD_AXIS_MOTION &&
                event.type<=SDL_EVENT_GAMEPAD_REMAPPED) {
                if (focused) queue();
                continue;
            }
            switch (event.type) {
            case SDL_EVENT_GAMEPAD_ADDED:
                chooseController();
                continue;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (controller && event.gdevice.which == controllerId) {
                    queue();
                    releaseController();
                    chooseController();
                }
                continue;
            case SDL_EVENT_GAMEPAD_REMAPPED:
                if (controller && event.gdevice.which == controllerId) queue();
                continue;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (controller && focused && event.gaxis.which == controllerId) queue();
                continue;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (controller && focused && event.gbutton.which == controllerId) queue();
                continue;
            }
        }
        if (SDL_GetWindowFromEvent(&event) != window) continue;
        switch (event.type) {
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            events.close = true;
            break;
        case SDL_EVENT_WINDOW_MINIMIZED:
            changedState = true;
            minimized = true;
            discardInput();
            break;
        case SDL_EVENT_WINDOW_MAXIMIZED:
        case SDL_EVENT_WINDOW_RESTORED:
            changedState = true;
            minimized = false;
            events.resized = true;
            events.suspended = true;
            break;
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            events.resized = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            focused = false;
            discardInput();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            focused = true;
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (textInput && focused) queue();
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (event.key.repeat) break;
            [[fallthrough]];
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
            // Mouse capture, queued synthetic events and in-flight key
            // transitions can still target an unfocused window.
            if (focused) queue();
            break;
        }
    }
    // Reconcile with the OS if a minimize/restore notification was dropped.
    if (!changedState) {
        const bool actual = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
        if (minimized && !actual) events.suspended = events.resized = true;
        if (!minimized && actual) discardInput();
        minimized = actual;
    }
    return events;
}

void Application::Platform::wait() const { SDL_WaitEventTimeout(nullptr,25); }
void Application::Platform::delayRetry() const { SDL_Delay(5); }

} // namespace cosmic
