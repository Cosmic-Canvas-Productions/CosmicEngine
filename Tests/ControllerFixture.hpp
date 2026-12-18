#pragma once

#include <Platform/Controls.hpp>
#include <SDL3/SDL.h>
#include <array>
#include <stdexcept>

namespace cosmic::tests {

inline void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
inline constexpr auto bindings = std::array{
    ActionBinding{Controls::keyboard(SDL_SCANCODE_R),1},
    ActionBinding{Controls::mouse(SDL_BUTTON_RIGHT),1},
    ActionBinding{Controls::mouse(SDL_BUTTON_LEFT),2},
    ActionBinding{Controls::gamepad(SDL_GAMEPAD_BUTTON_SOUTH),1},
    ActionBinding{Controls::gamepad(SDL_GAMEPAD_BUTTON_NORTH),64},
    ActionBinding{Controls::leftTrigger,3}, ActionBinding{Controls::rightTrigger,4},
    ActionBinding{Controls::keyboard(SDL_SCANCODE_A),Controls::Left},
    ActionBinding{Controls::keyboard(SDL_SCANCODE_D),Controls::Right},
    ActionBinding{Controls::gamepad(SDL_GAMEPAD_BUTTON_DPAD_UP),Controls::Up}
};
inline constexpr auto high = uint64_t{1}<<63;

struct VirtualPad {
    SDL_JoystickID id{};
    SDL_Joystick* handle{};
    void attach(uint16_t product) {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0x1209;
        desc.product_id = product;
        desc.name = "Cosmic virtual controls";
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        id = SDL_AttachVirtualJoystick(&desc);
        check(id && SDL_IsGamepad(id),"Failed to attach a virtual gamepad");
        handle = SDL_OpenJoystick(id);
        check(handle != nullptr,"Failed to open a virtual joystick");
    }
    void button(SDL_GamepadButton index, bool down) {
        check(SDL_SetJoystickVirtualButton(handle,index,down),"Set virtual gamepad button");
    }
    void stick(int16_t x, int16_t y) {
        check(SDL_SetJoystickVirtualAxis(handle,SDL_GAMEPAD_AXIS_LEFTX,x) &&
              SDL_SetJoystickVirtualAxis(handle,SDL_GAMEPAD_AXIS_LEFTY,y),"Set virtual gamepad stick");
    }
    void detach() {
        SDL_CloseJoystick(handle);
        handle = nullptr;
        check(SDL_DetachVirtualJoystick(id),"Detach virtual gamepad");
        id = 0;
    }
    ~VirtualPad() {
        if (handle) SDL_CloseJoystick(handle);
        if (id) SDL_DetachVirtualJoystick(id);
    }
};

} // namespace cosmic::tests
