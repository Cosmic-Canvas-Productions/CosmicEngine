#include "Controls.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace cosmic {

static_assert(SDL_SCANCODE_A == 4 && SDL_SCANCODE_1 == 30 && SDL_SCANCODE_RETURN == 40 &&
              SDL_SCANCODE_SPACE == 44 && SDL_SCANCODE_F1 == 58 && SDL_SCANCODE_RIGHT == 79 &&
              SDL_SCANCODE_LCTRL == 224 && SDL_SCANCODE_RCTRL == 228 && SDL_SCANCODE_COUNT == 512);
static_assert(SDL_GAMEPAD_BUTTON_SOUTH == 0 && SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14 &&
              SDL_GAMEPAD_BUTTON_COUNT <= 32);
static_assert(SDL_BUTTON_LEFT == 1 && SDL_BUTTON_X2 == 5);

void Controls::bind(std::span<const ActionBinding> bindings) {
    std::vector<ActionBinding> digital, axes;
    for (auto pair : bindings) {
        const auto code = pair.source;
        if (!(code > 0 && code <= 516) && !(code >= 544 && code < 544+SDL_GAMEPAD_BUTTON_COUNT) &&
            code != leftTrigger && code != rightTrigger)
            throw std::invalid_argument("Invalid physical input code");
        if (pair.action <= 64) digital.push_back(pair);
        else if (pair.action <= Up) axes.push_back({code,uint16_t(pair.action-64)});
        else throw std::invalid_argument("Unknown movement action");
    }
    // Retain the previous published masks until both halves validate.
    auto next = buttons, nextMovement = movement;
    next.bind(digital);
    nextMovement.bind(axes);
    buttons = next;
    movement = nextMovement;
    x = y = 0;
}

void Controls::update(unsigned code, bool down) noexcept {
    buttons.set(code,down);
    movement.set(code,down);
}

void Controls::cancel() noexcept {
    buttons.cancel();
    movement.cancel();
    x = y = 0;
}

void Controls::disconnect() noexcept {
    for (unsigned i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) update(544+i,false);
    update(leftTrigger,false);
    update(rightTrigger,false);
    x = y = 0;
}

void Controls::apply(const SDL_Event& e) noexcept {
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (!e.key.repeat) update(keyboard(e.key.scancode),e.key.down);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        update(mouse(e.button.button),e.button.down);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (e.gbutton.button < SDL_GAMEPAD_BUTTON_COUNT)
            update(gamepad(SDL_GamepadButton(e.gbutton.button)),e.gbutton.down);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        switch (e.gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: x = e.gaxis.value; break;
        case SDL_GAMEPAD_AXIS_LEFTY: y = e.gaxis.value; break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
            // Hysteresis prevents noise near a single threshold from
            // repeating a press. SDL triggers report 0..32767.
            if (e.gaxis.value >= 18022 || e.gaxis.value <= 13107)
                update(e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? leftTrigger : rightTrigger,
                       e.gaxis.value >= 18022);
            break;
        }
        break;
    case SDL_EVENT_GAMEPAD_REMAPPED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        disconnect();
        break;
    }
}

void Controls::advance() noexcept {
    input.buttons = buttons.step();
    const auto axes = movement.step().held;
    const auto normalize = [](int16_t value) { return float(value)/(value < 0 ? 32768.f : 32767.f); };
    const float horizontal = normalize(x), vertical = -normalize(y);
    const auto length = std::sqrt(horizontal*horizontal+vertical*vertical);
    constexpr float deadzone = .18f;
    const float gain = length > deadzone ? (std::min(length,1.f)-deadzone)/((1.f-deadzone)*length) : 0;
    // A held pair of opposite directions intentionally cancels to zero.
    const auto direction = [&](unsigned bit, float analog) {
        const auto pair = (axes>>bit)&3;
        return pair ? float((pair>>1) != 0)-float((pair&1) != 0) : std::clamp(analog*gain,-1.f,1.f);
    };
    input.horizontal = direction(0,horizontal);
    input.vertical = direction(2,vertical);
}

} // namespace cosmic
