#pragma once

#include <Core/Actions.hpp>
#include <SDL3/SDL_events.h>

namespace cosmic {

struct GameplayInput {
    float horizontal{}, vertical{};
    ActionState buttons;
};

// Bind any number of physical controls to the same action. IDs 1..64
// are game buttons. Four additional bindings supply the movement axes.
class Controls final {
public:
    enum Movement : uint16_t { Left = 65, Right, Down, Up };
    static constexpr uint16_t keyboard(SDL_Scancode code) noexcept {
        return code > SDL_SCANCODE_UNKNOWN && code < SDL_SCANCODE_COUNT ? uint16_t(code) : 0;
    }
    static constexpr uint16_t mouse(uint8_t button) noexcept {
        return button >= 1 && button <= 5 ? uint16_t(511+button) : 0;
    }
    static constexpr uint16_t gamepad(SDL_GamepadButton button) noexcept {
        return button >= 0 && button < SDL_GAMEPAD_BUTTON_COUNT ? uint16_t(544+button) : 0;
    }
    static constexpr uint16_t leftTrigger = 576, rightTrigger = 577;

    Controls() = default;
    explicit Controls(std::span<const ActionBinding> bindings) { bind(bindings); }
    // Replacement is atomic. Existing holds are released on the next tick.
    void bind(std::span<const ActionBinding> bindings);
    bool bound(unsigned source) const noexcept { return buttons.bound(source) || movement.bound(source); }

    // Application drives these for the attached map. Native adapters can
    // also feed events explicitly and advance once per fixed update.
    void apply(const SDL_Event& event) noexcept;
    void tap(unsigned action) { buttons.tap(action); }
    void cancel() noexcept;
    void discardPulses() noexcept { buttons.discardPulses(); }
    void advance() noexcept;
    const GameplayInput& current() const noexcept { return input; }

private:
    ActionMap buttons, movement;
    GameplayInput input;
    int16_t x{}, y{};

    void update(unsigned code, bool down) noexcept;
    void disconnect() noexcept;
};

} // namespace cosmic
