#define SDL_MAIN_HANDLED
#include <Application/Application.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace cosmic;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
constexpr auto bindings = std::array{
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
constexpr auto high = uint64_t{1}<<63;

void key(SDL_WindowID id, SDL_Scancode code, bool down) {
    SDL_Event e{};
    e.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.windowID = id;
    e.key.scancode = code;
    e.key.down = down;
    check(SDL_PushEvent(&e),"Queue key");
}
void mouse(SDL_WindowID id, uint8_t button, bool down) {
    SDL_Event e{};
    e.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = id;
    e.button.button = button;
    e.button.down = down;
    check(SDL_PushEvent(&e),"Queue mouse");
}
void focus(SDL_WindowID id, bool gained) {
    SDL_Event e{};
    e.window.type = gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = id;
    check(SDL_PushEvent(&e),"Queue focus");
}
void analog() {
    Controls controls(bindings);
    const auto axis = [&](SDL_GamepadAxis channel, int16_t value) {
        SDL_Event e{};
        e.gaxis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        e.gaxis.axis = uint8_t(channel);
        e.gaxis.value = value;
        controls.apply(e);
        controls.advance();
        return controls.current();
    };
    check(axis(SDL_GAMEPAD_AXIS_LEFTX,5000).horizontal == 0,"Stick deadzone");
    check(axis(SDL_GAMEPAD_AXIS_LEFTX,INT16_MIN).horizontal == -1,"Negative endpoint");
    const auto diagonal = axis(SDL_GAMEPAD_AXIS_LEFTY,INT16_MIN);
    check(std::abs(diagonal.vertical-.70710678f) < .00001f && diagonal.vertical == -diagonal.horizontal,
          "Stick diagonal");
    check(!axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,18021).buttons.held,"Early trigger");
    check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,18022).buttons.wentDown(3),"Trigger press");
    check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,13108).buttons == ActionState{4,0,0},"Trigger chatter");
    check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,13107).buttons.wentUp(3),"Trigger release");
    check(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,32767).buttons.wentDown(4),"Right trigger");
    for (auto bad : {ActionBinding{0,1},ActionBinding{517,4},ActionBinding{1023,64},ActionBinding{4,69},
                     ActionBinding{4,0},ActionBinding{5,68}}) {
        bool rejected = false;
        try { controls.bind(std::array{ActionBinding{5,68},bad}); }
        catch (const std::invalid_argument&) { rejected = true; }
        controls.advance();
        check(rejected && controls.current().buttons == ActionState{8,0,0} &&
              controls.current().horizontal == diagonal.horizontal,"Invalid bindings modified controls");
    }
    controls.bind({});
    controls.advance();
    check(controls.current().buttons == ActionState{0,0,8} && controls.current().horizontal == 0,"Rebinding");
}

void capturedPointer() {
    Application app({.width=320,.height=180,.mode=WindowMode::Hidden,.schedule={{120,12},3},.frameLimit=4});
    auto window=SDL_GetWindowID(app.window());
    Controls controls(bindings);
    ApplicationCallbacks game;
    game.controls=&controls;
    unsigned raw{},captured{};
    auto click=[&]() { mouse(window,SDL_BUTTON_LEFT,true); mouse(window,SDL_BUTTON_LEFT,false); };
    game.start=[&] { click(); };
    game.input=[&](const SDL_Event& event) { if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN) ++raw; };
    game.capture=[&](const SDL_Event& event) {
        if (event.type!=SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button!=SDL_BUTTON_LEFT || captured==2)
            return false;
        controls.tap(64);
        ++captured;
        return true;
    };
    game.frame.fixedUpdate=[&](const FixedTime& time) {
        auto pulses=time.tick==1 || time.tick==4 ? high : time.tick==7 ? 2ull : 0ull;
        check(controls.current().buttons==ActionState{0,pulses,pulses},"Forwarded or repeated a UI click");
    };
    game.frame.render=[&](const FrameTime& frame) {
        if (frame.index<2 && !frame.attempt) {
            click();
            return FrameResult::Retry;
        }
        return FrameResult::Complete;
    };
    const auto stats=app.run(game);
    check(raw==3 && captured==2 && stats.fixedTicks==12 && stats.retries==2,"UI capture delivery");
}

void keyboardAndMouse() {
    Application app({.width=320,.height=180,.mode=WindowMode::Hidden,.schedule={{120,12},3},.frameLimit=8});
    const auto id = SDL_GetWindowID(app.window());
    Controls controls(bindings);
    ApplicationCallbacks game;
    game.controls = &controls;
    game.start = [&] {
        key(id,SDL_SCANCODE_A,true);
        key(id,SDL_SCANCODE_R,true);
        mouse(id,SDL_BUTTON_LEFT,true);
        mouse(id,SDL_BUTTON_LEFT,false);
    };
    game.frame.begin = [&](const FrameTime& frame) {
        if (frame.index == 4) app.control(SimulationCommand::Pause);
        if (frame.index == 5) app.control(SimulationCommand::Step);
        if (frame.index == 6) app.control(SimulationCommand::Resume);
    };
    game.frame.fixedUpdate = [&](const FixedTime& tick) {
        const auto& input = controls.current();
        const auto n = tick.tick;
        const ActionState expected{
            n <= 6 || (14 <= n && n <= 16) ? 1u : 0u,
            n == 1 ? 3u : n == 10 || n == 14 ? 1u : n == 13 ? 2u : 0u,
            n == 1 || n == 13 ? 2u : n == 7 || n == 10 || n == 17 ? 1u : 0u
        };
        check(input.buttons == expected,"Duplicate or missing button transition");
        check(input.horizontal == (n <= 3 ? -1.f : n <= 6 ? 1.f : 0.f),"Wrong direction");
    };
    game.frame.render = [&](const FrameTime& frame) {
        switch (frame.index) {
        case 0:
            check(controls.current().buttons == ActionState{1,0,0},"Input changed on retry");
            if (!frame.attempt) {
                mouse(id,SDL_BUTTON_RIGHT,true);
                key(id,SDL_SCANCODE_R,false);
                key(id,SDL_SCANCODE_A,false);
                key(id,SDL_SCANCODE_D,true);
                return FrameResult::Retry;
            }
            if (frame.attempt == 1) return FrameResult::Subframe;
            break;
        case 1:
            mouse(id,SDL_BUTTON_LEFT,true);
            focus(id,false);
            mouse(id,SDL_BUTTON_LEFT,true);
            key(id,SDL_SCANCODE_A,true);
            break;
        case 2:
            focus(id,true);
            key(id,SDL_SCANCODE_R,true);
            key(id,SDL_SCANCODE_R,false);
            break;
        case 3: // A complete tap while paused is ignored.
            key(id,SDL_SCANCODE_R,true);
            key(id,SDL_SCANCODE_R,false);
            break;
        case 4:
            mouse(id,SDL_BUTTON_LEFT,true);
            mouse(id,SDL_BUTTON_LEFT,false);
            break;
        case 5: key(id,SDL_SCANCODE_R,true); break;
        case 6:
            for (int i = 0; i < 4097; ++i) {
                SDL_Event e{};
                e.motion.type = SDL_EVENT_MOUSE_MOTION;
                e.motion.windowID = id;
                check(SDL_PushEvent(&e),"Queue overflow fixture");
            }
            break;
        }
        return FrameResult::Complete;
    };
    const auto result = app.run(game);
    check(result.frames == 8 && result.fixedTicks == 19 && result.retries == 1 &&
          result.subframes == 1 && result.droppedEvents == 4096,"Unexpected control schedule");
}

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

void gamepads() {
    // Limit this process to its own two virtual gamepads. No physical
    // device, window focus or user input is required to exercise SDL.
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,"0x1209/0xc081,0x1209/0xc082",SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1",SDL_HINT_OVERRIDE);
    check(SDL_Init(SDL_INIT_GAMEPAD),"Initialize the external gamepad owner");
    {
        VirtualPad first, second;
        Application app({.width=320,.height=180,.mode=WindowMode::Hidden,.schedule={{120,12},1},
                         .frameLimit=8,.gamepad=true});
        const auto id = SDL_GetWindowID(app.window());
        Controls controls(bindings);
        ApplicationCallbacks game;
        game.controls = &controls;
        game.start = [&] {
            first.attach(0xc081);
            focus(id,true);
        };
        game.frame.fixedUpdate = [&](const FixedTime& time) {
            const auto& input = controls.current();
            const auto n = time.tick;
            const ActionState expected{
                n == 2 || n == 3 ? 1u : n == 5 ? high : 0u,
                n == 2 ? 1u : n == 5 ? high : 0u,
                n == 4 ? 1u : n == 6 ? high : 0u
            };
            if (input.buttons != expected || input.horizontal != (n == 2 || n == 3 ? 1.f : 0.f) ||
                input.vertical != (n == 7 ? 1.f : 0.f)) {
                std::cerr << "Virtual pad tick " << n << " got " << input.buttons.held << '/'
                          << input.buttons.pressed << '/' << input.buttons.released << ", stick "
                          << input.horizontal << ',' << input.vertical << std::endl;
                throw std::runtime_error("Incorrect active controller input");
            }
        };
        game.frame.render = [&](const FrameTime& frame) {
            switch (frame.index) {
            case 0:
                first.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
                first.stick(INT16_MAX,0);
                second.attach(0xc082);
                break;
            case 1:
                second.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
                second.stick(INT16_MIN,0);
                break;
            case 2:
                second.button(SDL_GAMEPAD_BUTTON_SOUTH,false);
                second.stick(0,0);
                SDL_UpdateJoysticks();
                first.detach();
                break;
            case 3: second.button(SDL_GAMEPAD_BUTTON_NORTH,true); break;
            case 4:
                focus(id,false);
                second.stick(24000,0);
                break;
            case 5:
                focus(id,true);
                second.button(SDL_GAMEPAD_BUTTON_NORTH,false);
                second.stick(0,INT16_MIN);
                break;
            case 6: second.detach(); break;
            }
            SDL_UpdateJoysticks();
            return FrameResult::Complete;
        };
        const auto result = app.run(game);
        check(result.fixedTicks == 8 && !result.droppedEvents,"Unexpected controller run");
    }
    check(SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_WasInit(SDL_INIT_VIDEO),"Application closed another subsystem owner");
    SDL_Quit();
}

} // namespace

int main() try {
    SDL_SetMainReady();
    analog();
    keyboardAndMouse();
    capturedPointer();
    gamepads();
    std::cout << "Fixed input, focus, retry, pause, overflow, radial stick, triggers and virtual hotplug passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << " (" << SDL_GetError() << ")\n";
    SDL_Quit();
    return 1;
}
