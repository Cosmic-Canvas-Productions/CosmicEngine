#pragma once

#include <SDL3/SDL_events.h>
#include <bitset>

namespace cosmic {

// Bind continuous gameplay actions to physical keys. UI shortcuts use the
// layout-aware key and modifiers on individual keyboard events.
struct KeyAction {
    SDL_Scancode primary;
    SDL_Scancode alternate = SDL_SCANCODE_UNKNOWN;
};

struct KeyAxis {
    KeyAction negative, positive;
};

class Keyboard final {
public:
    bool held(KeyAction action) const noexcept {
        return test(down,action.primary) || test(down,action.alternate);
    }
    float axis(KeyAxis binding) const noexcept {
        return float(held(binding.positive)) - float(held(binding.negative));
    }
    bool pressed(SDL_Scancode key) const noexcept { return test(presses,key); }
    bool released(SDL_Scancode key) const noexcept { return test(releases,key); }

private:
    friend class Application;
    using Keys = std::bitset<SDL_SCANCODE_COUNT>;
    Keys down, presses, releases;

    static bool valid(SDL_Scancode key) noexcept { return key > SDL_SCANCODE_UNKNOWN && key < SDL_SCANCODE_COUNT; }
    static bool test(const Keys& keys, SDL_Scancode key) noexcept { return valid(key) && keys[key]; }
    void beginFrame() noexcept { presses.reset(); releases.reset(); }
    void clear() noexcept {
        releases |= down;
        down.reset();
        presses.reset();
    }
    void apply(const SDL_KeyboardEvent& key) noexcept {
        const auto code = key.scancode;
        if (!valid(code) || key.repeat || down[code] == key.down) return;
        down[code] = key.down;
        (key.down ? presses : releases)[code] = true;
    }
};

} // namespace cosmic
