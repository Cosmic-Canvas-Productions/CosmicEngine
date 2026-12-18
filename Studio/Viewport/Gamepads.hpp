#pragma once

#include "Viewport.h"
#include <SDL3/SDL.h>

#include <stdexcept>

// The Studio DLL owns a private SDL instance. Avalonia dispatches Windows
// input, so never pump the desktop queue through SDL or acquire SDL video.
struct CosmicStudioControllers final {
    CosmicStudioControllers() {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) throw std::runtime_error(SDL_GetError());
        // Studio uses snapshots. Do not accumulate events alongside audio.
        SDL_SetGamepadEventsEnabled(false);
        SDL_SetJoystickEventsEnabled(false);
    }
    CosmicStudioControllers(const CosmicStudioControllers&) = delete;
    CosmicStudioControllers& operator=(const CosmicStudioControllers&) = delete;
    ~CosmicStudioControllers() {
        if (device) SDL_CloseGamepad(device);
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }

    CosmicStudioPad read() noexcept {
        SDL_UpdateGamepads();
        if (device && !SDL_GamepadConnected(device)) {
            SDL_CloseGamepad(device);
            device = nullptr;
            nextSearch = 0;
        }
        // Keep the first device until removal. Enumeration allocates so only
        // try again when disconnected, at most four times a second.
        if (!device && SDL_GetTicks() >= nextSearch) {
            nextSearch = SDL_GetTicks()+250;
            int count{};
            auto* pads = SDL_GetGamepads(&count);
            for (int i=0; pads && !device && i<count; ++i) device = SDL_OpenGamepad(pads[i]);
            SDL_free(pads);
        }
        if (!device) return {};
        uint32_t buttons{};
        for (unsigned i=0; i<SDL_GAMEPAD_BUTTON_COUNT; ++i)
            if (SDL_GetGamepadButton(device,SDL_GamepadButton(i))) buttons |= uint32_t{1}<<i;
        return {SDL_GetGamepadID(device),buttons,
                SDL_GetGamepadAxis(device,SDL_GAMEPAD_AXIS_LEFTX),
                SDL_GetGamepadAxis(device,SDL_GAMEPAD_AXIS_LEFTY),
                SDL_GetGamepadAxis(device,SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                SDL_GetGamepadAxis(device,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)};
    }

private:
    SDL_Gamepad* device{};
    uint64_t nextSearch{};
};
