#define SDL_MAIN_HANDLED
#include "ControllerFixture.hpp"
#include "../Studio/Viewport/Gamepads.hpp"
#include "../Studio/Viewport/Playback.hpp"
#include <SDL3/SDL_main.h>

#include <iostream>

namespace {
using namespace cosmic::tests;

void studioGamepads() {
    // The Studio bridge runs without an SDL window. Restrict its private
    // joystick list to this process's test pads, as in the application case.
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,"0x1209/0xc081,0x1209/0xc082",SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1",SDL_HINT_OVERRIDE);
    check(SDL_Init(SDL_INIT_AUDIO),"Simulate concurrent Studio audio ownership");
    {
        CosmicStudioControllers source;
        check(!SDL_WasInit(SDL_INIT_VIDEO),"Studio took over the Windows message pump");
        VirtualPad first, second;
        first.attach(0xc081);
        std::array<CosmicStudioKey,bindings.size()> keys{};
        for (size_t i=0; i<bindings.size(); ++i) keys[i] = {bindings[i].source,bindings[i].action};
        CosmicStudioClock clock(keys);
        const auto tick = [&]() {
            const auto result = clock.plan(8333334);
            check(result.count==1 && !result.dropped,"Studio input clock skipped a tick");
            return result.input;
        };
        auto state = source.read();
        check(state.device==first.id,"Studio did not find the virtual gamepad");
        clock.pad(state);
        check(!tick().held,"Idle Studio gamepad pressed a button");
        first.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
        first.button(SDL_GAMEPAD_BUTTON_NORTH,true);
        first.stick(INT16_MIN,0);
        clock.pad(source.read());
        auto sample = tick();
        check(sample.held==(1|high) && !sample.pulses && sample.move.horizontal==-1,"Studio stick and face buttons");
        clock.pad(source.read());
        sample = tick();
        check(sample.held==(1|high) && !sample.pulses,"Repeated Studio gamepad edge");
        clock.cancel();
        sample = tick();
        check(!sample.held && !sample.pulses && !sample.move.horizontal,"Studio focus loss");
        clock.pad(source.read());
        check(tick().held==(1|high),"Focus regain lost Studio gamepad state");
        clock.key(SDL_SCANCODE_R,true);
        first.button(SDL_GAMEPAD_BUTTON_SOUTH,false);
        first.button(SDL_GAMEPAD_BUTTON_NORTH,false);
        first.button(SDL_GAMEPAD_BUTTON_DPAD_UP,true);
        first.stick(1000,1000);
        check(SDL_SetJoystickVirtualAxis(first.handle,SDL_GAMEPAD_AXIS_LEFT_TRIGGER,INT16_MAX),"Virtual trigger");
        clock.pad(source.read());
        sample = tick();
        check(sample.held==5 && sample.move.horizontal==0 && sample.move.vertical==1,"Studio trigger, deadzone, D-pad and key");
        second.attach(0xc082);
        second.button(SDL_GAMEPAD_BUTTON_NORTH,true);
        check(source.read().device==first.id,"Second controller stole capture");
        first.detach();
        state = source.read();
        check(state.device==second.id,"Studio failed to switch after hot unplug");
        clock.pad(state);
        sample = tick();
        check(sample.held==(1|high) && !sample.move.vertical,"Controller remap lost key or retained old trigger");
        second.detach();
        clock.pad(source.read());
        check(tick().held==1,"Device removal canceled a keyboard hold");
        clock.key(SDL_SCANCODE_R,false);
        check(!tick().held,"Controller removal left a stuck button");
    }
    check(SDL_WasInit(SDL_INIT_AUDIO) && !SDL_WasInit(SDL_INIT_GAMEPAD),"Studio changed audio ownership");
    SDL_Quit();
}

} // namespace

int main() try {
    SDL_SetMainReady();
    studioGamepads();
    std::cout << "Studio virtual controllers, mixed input, focus, hotplug and audio ownership passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << " (" << SDL_GetError() << ")\n";
    SDL_Quit();
    return 1;
}
