#pragma once

#include "Viewport.h"
#include <Core/FixedStepClock.hpp>
#include <Platform/Controls.hpp>

#include <vector>

struct CosmicStudioClock final {
    cosmic::FixedStepClock clock{{120,12}};
    cosmic::Controls input;
    CosmicStudioPad previous{};

    explicit CosmicStudioClock(std::span<const CosmicStudioKey> bindings) {
        std::vector<cosmic::ActionBinding> keys;
        keys.reserve(bindings.size());
        for (const auto& pair : bindings) keys.push_back({pair.source,pair.action});
        input.bind(keys);
    }

    void key(uint32_t source, bool down) noexcept {
        SDL_Event event{};
        if (source && source < 512) {
            event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            event.key.scancode = SDL_Scancode(source);
            event.key.down = down;
        } else if (source >= 512 && source <= 516) {
            event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            event.button.button = uint8_t(source-511);
            event.button.down = down;
        } else return;
        input.apply(event);
    }

    void pad(CosmicStudioPad state) noexcept {
        SDL_Event event{};
        if (previous.device != state.device && previous.device) {
            event.type = SDL_EVENT_GAMEPAD_REMOVED;
            input.apply(event);
            previous = {};
        }
        if (!state.device) return;
        const auto changed = previous.buttons ^ state.buttons;
        for (unsigned i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
            const auto mask = uint32_t{1}<<i;
            if (!(changed & mask)) continue;
            const bool down = (state.buttons & mask) != 0;
            event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
            event.gbutton.button = uint8_t(i);
            event.gbutton.down = down;
            input.apply(event);
        }
        const auto axis = [&](SDL_GamepadAxis control, int16_t last, int16_t value) {
            if (value == last) return;
            event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
            event.gaxis.axis = uint8_t(control);
            event.gaxis.value = value;
            input.apply(event);
        };
        axis(SDL_GAMEPAD_AXIS_LEFTX,previous.x,state.x);
        axis(SDL_GAMEPAD_AXIS_LEFTY,previous.y,state.y);
        axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,previous.leftTrigger,state.leftTrigger);
        axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,previous.rightTrigger,state.rightTrigger);
        previous = state;
    }

    void cancel() noexcept {
        input.cancel();
        previous = {};
    }

    CosmicStudioBatch plan(int64_t elapsed) {
        const auto batch = clock.advance(std::chrono::nanoseconds(elapsed));
        CosmicStudioBatch result{batch.dropped,batch.count,uint32_t(clock.untilNextTick().count()),{}};
        if (batch.count) {
            input.advance();
            const auto& sample = input.current();
            const auto buttons = sample.buttons.sample();
            result.input = {{sample.horizontal,sample.vertical},buttons.held,buttons.pulses};
        }
        return result;
    }
};
