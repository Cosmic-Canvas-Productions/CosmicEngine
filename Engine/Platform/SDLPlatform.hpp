#pragma once

#include <Application/Application.hpp>
#include <SDL3/SDL.h>

namespace cosmic {

// Private SDL adapter. Only pointer-free input event types can be deferred.
struct Application::Platform {
    struct Events { bool close{}, resized{}, suspended{}; uint64_t dropped{}; };
    const WindowMode mode;
    const uint64_t limit;
    const std::chrono::milliseconds timeout;
    std::pmr::vector<SDL_Event> input;
    SDL_Window* window{};
    bool initialized{}, ownsSDL{}, minimized{}, clearKeys{};
    bool gamepads{}, focused{true};
    SDL_Gamepad* controller{};
    SDL_JoystickID controllerId{};
    explicit Platform(const ApplicationConfig& config, std::pmr::memory_resource* memory);
    ~Platform();
    void show();
    Events poll();
    void wait() const;
    void delayRetry() const;
private:
    void release() noexcept;
    void chooseController() noexcept;
    void releaseController() noexcept;
    void discardInput() noexcept;
};

} // namespace cosmic
