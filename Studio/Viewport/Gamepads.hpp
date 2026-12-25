#pragma once

#include "Viewport.h"
#include <Platform/PadEvents.hpp>
#include <SDL3/SDL.h>

#include <stdexcept>

// The Studio DLL owns a private SDL instance. Avalonia dispatches Windows
// input, so never pump the desktop queue through SDL or acquire SDL video.
struct CosmicStudioControllers final {
    CosmicStudioControllers() {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) throw std::runtime_error(SDL_GetError());
        // The legacy snapshot reader does not consume events.
        SDL_SetGamepadEventsEnabled(false);
        SDL_SetJoystickEventsEnabled(false);
    }
    CosmicStudioControllers(const CosmicStudioControllers&) = delete;
    CosmicStudioControllers& operator=(const CosmicStudioControllers&) = delete;
    ~CosmicStudioControllers() {
        pads.close();
        if (device) SDL_CloseGamepad(device);
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }

    uint32_t poll(CosmicPhysicalEvent* output,uint32_t capacity,bool renew) {
        if (!output || capacity<512) throw std::invalid_argument("Insufficient Studio input event capacity");
        if (!listening) {
            // SDL's gamepad mapper observes joystick events. Both classes must be enabled.
            SDL_SetJoystickEventsEnabled(true);
            SDL_SetGamepadEventsEnabled(true);
            listening=true;
            renew=true;
        }
        SDL_UpdateGamepads();
        uint32_t used=0;
        bool dropped=false;
        auto send=[&](const CosmicPhysicalEvent& event) {
            if (used<capacity) output[used++]=event;
            else dropped=true;
        };
        // Only consume the private joystick and gamepad ranges. Never dispatch
        // desktop, audio or window events from the Avalonia UI thread.
        std::array<SDL_Event,64> batch{};
        int n{};
        do {
            n=SDL_PeepEvents(batch.data(),int(batch.size()),SDL_GETEVENT,
                SDL_EVENT_GAMEPAD_AXIS_MOTION,SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
            if (n<0) throw std::runtime_error(SDL_GetError());
            if (!renew) for (int i=0;i<n;++i) pads.receive(batch[i],send);
        } while (n==int(batch.size()));
        SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION,SDL_EVENT_JOYSTICK_UPDATE_COMPLETE);
        pads.reconcile(send,renew);
        if (dropped) {
            // A whole resynchronization fits in 8*(32+6+1)+1 records.
            used=0;
            send(CosmicPhysicalEvent{CosmicEventCancel});
            pads.reconcile(send,true);
        }
        return used;
    }

    uint32_t count() const noexcept { return pads.count(); }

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
            auto* available = SDL_GetGamepads(&count);
            for (int i=0; available && !device && i<count; ++i) device = SDL_OpenGamepad(available[i]);
            SDL_free(available);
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
    cosmic::managed::PadEvents pads;
    bool listening{};
    SDL_Gamepad* device{};
    uint64_t nextSearch{};
};
