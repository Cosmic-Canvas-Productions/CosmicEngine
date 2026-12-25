#pragma once

#include <Application/Application.hpp>
#include <SDL3/SDL.h>
#include <memory>

namespace cosmic {

// Private SDL adapter. Text input owns a copy because SDL's string expires
// before the next logical frame when a render attempt must be retried.
struct Application::Platform {
    struct Events { bool close{}, resized{}, suspended{}; uint64_t dropped{}; };
    const WindowMode mode;
    const uint64_t limit;
    const std::chrono::milliseconds timeout;
    std::pmr::vector<SDL_Event> input;
    std::pmr::vector<std::unique_ptr<char[]>> text;
    SDL_Window* window{};
    bool initialized{}, ownsSDL{}, minimized{}, clearKeys{};
    bool gamepads{}, focused{true};
    bool allGamepads{}, textInput{};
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
