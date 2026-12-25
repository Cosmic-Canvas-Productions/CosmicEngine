#define SDL_MAIN_HANDLED
#include <Application/Application.hpp>
#include "ControllerFixture.hpp"
#include "../Player/Native/Input.hpp"
#include "../Studio/Viewport/Gamepads.hpp"
#include "../Studio/Viewport/Playback.hpp"
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace cosmic::tests;

struct PlayerEvents {
    std::vector<CosmicPhysicalEvent> values;
    std::string text;
    static int32_t receive(void* context,const CosmicPhysicalEvent* event,uint64_t,CosmicTickInput*) {
        auto& self=*static_cast<PlayerEvents*>(context);
        if (event->kind==CosmicEventText) self.text+=event->text;
        auto copy=*event;
        copy.text=nullptr;
        self.values.push_back(copy);
        return 0;
    }
    int count(uint32_t kind,uint32_t device=0,uint32_t code=0,int value=0) const {
        int total{};
        for (const auto& event:values)
            if (event.kind==kind && event.device==device && event.code==code && event.value==value) ++total;
        return total;
    }
};

void playerInputs() {
    using namespace cosmic;
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,"0x1209/0xc081,0x1209/0xc082",SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1",SDL_HINT_OVERRIDE);
    Application app({.width=320,.height=180,.mode=WindowMode::Hidden,.schedule={{120,12},1},
                     .frameLimit=5,.allGamepads=true,.textInput=true});
    VirtualPad first,second;
    PlayerEvents log;
    player::InputDriver driver{&log,&PlayerEvents::receive};
    player::Input source(driver,app.window());
    const auto window=SDL_GetWindowID(app.window());
    auto push=[](SDL_Event e) { check(SDL_PushEvent(&e),"Queue Player event"); };
    auto focus=[&](bool gain) {
        SDL_Event e{};
        e.window.type=gain ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
        e.window.windowID=window;
        push(e);
    };
    auto text=[&](const char* utf8) {
        SDL_Event e{};
        e.text.type=SDL_EVENT_TEXT_INPUT;
        e.text.windowID=window;
        e.text.text=utf8;
        push(e);
    };
    ApplicationCallbacks game;
    game.start=[&] {
        first.attach(0xc081);
        second.attach(0xc082);
        focus(true);
    };
    game.input=[&](const SDL_Event& event) { source.receive(event); };
    game.cancelInput=[&] { source.cancel(); };
    game.frame.begin=[&](const FrameTime&) { if (app.focused()) source.reconcile(); };
    game.frame.fixedUpdate=[](const FixedTime&) {};
    game.frame.render=[&](const FrameTime& frame) {
        switch (frame.index) {
        case 0:
            if (!frame.attempt) {
                for (uint8_t code=1;code<=5;++code) for (bool down:{true,false}) {
                    SDL_Event e{};
                    e.button.type=down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                    e.button.windowID=window;
                    e.button.button=code;
                    e.button.down=down;
                    push(e);
                }
                for (int i=0;i<3;i++) {
                    SDL_Event e{};
                    e.key.type=i==2 ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN;
                    e.key.windowID=window;
                    e.key.scancode=SDL_SCANCODE_Q;
                    e.key.down=i!=2;
                    e.key.repeat=i==1;
                    push(e);
                }
                SDL_Event motion{};
                motion.motion.type=SDL_EVENT_MOUSE_MOTION;
                motion.motion.windowID=window;
                motion.motion.x=160; motion.motion.y=90;
                motion.motion.xrel=16; motion.motion.yrel=-18;
                push(motion);
                SDL_Event wheel{};
                wheel.wheel.type=SDL_EVENT_MOUSE_WHEEL;
                wheel.wheel.windowID=window;
                wheel.wheel.direction=SDL_MOUSEWHEEL_FLIPPED;
                wheel.wheel.x=.25f;wheel.wheel.y=1.f;
                push(wheel);
                text("A");
                first.button(SDL_GAMEPAD_BUTTON_EAST,true);
                SDL_UpdateGamepads();
                first.button(SDL_GAMEPAD_BUTTON_EAST,false);
                second.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
                SDL_UpdateGamepads();
                return FrameResult::Retry;
            }
            check(log.text.empty(),"Player dispatched during retry");
            text("\xe7\x95\x8c");
            break;
        case 1: {
            check(log.text=="A\xe7\x95\x8c","SDL text across a renderer retry");
            for (unsigned button=1;button<=5;button++) for (int value:{0,1})
                check(log.count(CosmicEventButton,0,button,value)==1,"Lost or repeated Player mouse edge");
            check(log.count(CosmicEventKey,0,SDL_SCANCODE_Q,1)==1 &&
                  log.count(CosmicEventKey,0,SDL_SCANCODE_Q,0)==1,"Player key repeat or missing release");
            bool moved{},scrolled{};
            for (const auto& event:log.values) {
                if (event.kind==CosmicEventMotion && event.width && event.height &&
                    event.x*2==float(event.width) && event.y*2==float(event.height) &&
                    event.dx*20==float(event.width) && -event.dy*10==float(event.height)) moved=true;
                if (event.kind==CosmicEventWheel && event.x==-.25f && event.y==-1.f) scrolled=true;
            }
            check(moved && scrolled,"Drawable motion and wheel mapping");
            check(log.count(CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,1)==1 &&
                  log.count(CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,0)==1 &&
                  log.count(CosmicEventPadButton,second.id,SDL_GAMEPAD_BUTTON_SOUTH,1)==1,
                  "Player lost gamepad transitions between snapshots");
            log={};
            focus(false);
            text("unfocused");
            break;
        }
        case 2:
            check(log.text.empty() && log.count(CosmicEventCancel)==1,"Player focus cancellation");
            focus(true);
            break;
        case 3:
            check(log.count(CosmicEventPadButton,second.id,SDL_GAMEPAD_BUTTON_SOUTH,1)==1,
                  "Player focus recovery");
            second.detach();
            break;
        case 4:
            check(std::any_of(log.values.begin(),log.values.end(),[](auto& event) {
                return event.kind==CosmicEventDisconnect;
            }),"Player hotplug");
            break;
        }
        return FrameResult::Complete;
    };
    auto result=app.run(game);
    check(result.fixedTicks==5 && result.retries==1 && !result.droppedEvents,"Unexpected Player schedule");
}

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

        std::array<CosmicPhysicalEvent,512> events{};
        auto poll=[&](bool renew=false) {
            return std::span(events).first(source.poll(events.data(),uint32_t(events.size()),renew));
        };
        auto has=[](auto batch,uint32_t kind,uint32_t id,uint32_t code,int value) {
            for (const auto& event:batch)
                if (event.kind==kind && event.device==id && event.code==code && event.value==value) return true;
            return false;
        };
        first.attach(0xc081);
        second.attach(0xc082);
        auto data=poll(true);
        check(source.count()==2 && has(data,CosmicEventConnect,first.id,0,0) &&
              has(data,CosmicEventConnect,second.id,0,0),"Two Studio controller slots");
        first.button(SDL_GAMEPAD_BUTTON_EAST,true);
        SDL_UpdateGamepads();
        first.button(SDL_GAMEPAD_BUTTON_EAST,false);
        SDL_UpdateGamepads();
        second.button(SDL_GAMEPAD_BUTTON_SOUTH,true);
        check(SDL_SetJoystickVirtualAxis(second.handle,SDL_GAMEPAD_AXIS_RIGHTX,22222),"Set right stick");
        data=poll();
        check(has(data,CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,1) &&
              has(data,CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,0),
              "Studio lost a press and release between snapshots");
        check(has(data,CosmicEventPadButton,second.id,SDL_GAMEPAD_BUTTON_SOUTH,1) &&
              has(data,CosmicEventPadAxis,second.id,SDL_GAMEPAD_AXIS_RIGHTX,22222),
              "Studio lost second controller input");
        check(poll().empty(),"Repeated a Studio controller transition");
        first.button(SDL_GAMEPAD_BUTTON_EAST,true);
        SDL_UpdateGamepads();
        first.button(SDL_GAMEPAD_BUTTON_EAST,false);
        data=poll(true);
        check(!has(data,CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,1) &&
              has(data,CosmicEventPadButton,second.id,SDL_GAMEPAD_BUTTON_SOUTH,1),
              "Studio focus restoration leaked taps or dropped a hold");
        for (int i=0;i<600;++i) {
            SDL_Event event{};
            event.gbutton.type=i%2==0 ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
            event.gbutton.which=first.id;
            event.gbutton.button=SDL_GAMEPAD_BUTTON_EAST;
            event.gbutton.down=i%2==0;
            check(SDL_PushEvent(&event),"Queue Studio overflow");
        }
        data=poll();
        check(!data.empty() && data.front().kind==CosmicEventCancel &&
            has(data,CosmicEventConnect,first.id,0,0) && has(data,CosmicEventConnect,second.id,0,0) &&
            !has(data,CosmicEventPadButton,first.id,SDL_GAMEPAD_BUTTON_EAST,1) &&
            has(data,CosmicEventPadButton,second.id,SDL_GAMEPAD_BUTTON_SOUTH,1) && poll().empty(),
            "Studio gamepad queue overflow failed to publish a coherent snapshot");
        auto previous=first.id;
        first.detach();
        first.attach(0xc081);
        data=poll();
        check(source.count()==2 && has(data,CosmicEventDisconnect,previous,0,0) &&
              has(data,CosmicEventConnect,first.id,0,0),"Studio did not replace a disconnected pad");
    }
    check(SDL_WasInit(SDL_INIT_AUDIO) && !SDL_WasInit(SDL_INIT_GAMEPAD),"Studio changed audio ownership");
    SDL_Quit();
}

} // namespace

int main() try {
    SDL_SetMainReady();
    studioGamepads();
    playerInputs();
    std::cout << "Player and Studio controllers, mouse chords, text, retry, focus, hotplug and audio ownership passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << " (" << SDL_GetError() << ")\n";
    SDL_Quit();
    return 1;
}
