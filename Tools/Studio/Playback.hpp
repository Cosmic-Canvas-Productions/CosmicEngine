#pragma once

#include "Viewport.h"
#include <Core/FixedStepClock.hpp>
#include <Platform/Controls.hpp>

#include <vector>

struct CosmicStudioClock final {
    cosmic::FixedStepClock clock{{120,12}};
    cosmic::Controls input;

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
