#pragma once

#include <SDL3/SDL.h>
#include "Timing.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace cosmic::player {

// The host borrows this fixed-width event tape synchronously. Each row is
// injected once, before polling its frame. Nothing is sent to the desktop.
struct WindowEvent {
    uint32_t frame,kind,code;
    float x,y;
    char text[64];
};
static_assert(sizeof(WindowEvent)==84);

struct WindowOptions {
    enum : uint32_t { Fullscreen=1, DeveloperKeys=2, EscapeExits=4, VisibleRun=8 };
    uint32_t size=sizeof(WindowOptions),flags=DeveloperKeys|EscapeExits,display{},maxCatchUp=12;
    const WindowEvent* events{};
    uint32_t count{},expectedTicks{};
    LaunchTimes launch;

    void validate(bool check,uint32_t frames) const {
        if (size!=sizeof(WindowOptions) || (flags&~15u) || display>256 || !maxCatchUp || maxCatchUp>120 ||
            bool(count)!=bool(events) || count>65536 || (count && !check) ||
            (expectedTicks && (!count || expectedTicks>uint64_t(frames)*4)))
            throw std::invalid_argument("Invalid window settings");
        uint32_t perFrame{};
        for (uint32_t i=0;i<count;++i) {
            const auto& e=events[i];
            if (!i || e.frame!=events[i-1].frame) perFrame=0;
            if (e.frame>=frames || (i && e.frame<events[i-1].frame) || ++perFrame>1024 ||
                !e.kind || e.kind>6 ||
                (e.kind<=2 && (!e.code || e.code>=SDL_SCANCODE_COUNT)) ||
                (e.kind==3 && (!*e.text || !std::memchr(e.text,0,sizeof(e.text)))) ||
                (e.kind>=4 && (!(e.x>=0 && e.x<=1) || !(e.y>=0 && e.y<=1))))
                throw std::invalid_argument("Invalid window event");
        }
    }

    void configure(SDL_Window* window,bool interactive,bool diagnostics) const {
        if (!window) return;
        if (display) {
            int countDisplays{};
            auto* monitors=SDL_GetDisplays(&countDisplays);
            const bool available=monitors && countDisplays>0 && display<=uint32_t(countDisplays);
            auto chosen=available ? monitors[display-1] : SDL_GetPrimaryDisplay();
            SDL_free(monitors);
            if (!available) std::cerr << "Requested display " << display << " is unavailable. Using the primary display." << std::endl;
            if (chosen) {
                const int center=int(SDL_WINDOWPOS_CENTERED_DISPLAY(chosen));
                if (!SDL_SetWindowPosition(window,center,center)) throw std::runtime_error(SDL_GetError());
            }
        }
        // Never allow a hidden test to take over the user's monitor.
        if (interactive && (flags&Fullscreen) && !SDL_SetWindowFullscreen(window,true))
            throw std::runtime_error(SDL_GetError());
        if (diagnostics)
            std::cout << "Window display=" << SDL_GetDisplayForWindow(window) << " fullscreen=" << bool(interactive && (flags&Fullscreen))
                      << " developerKeys=" << bool(flags&DeveloperKeys) << " escapeExits=" << bool(flags&EscapeExits)
                      << " maxCatchUp=" << maxCatchUp << " testEvents=" << count << std::endl;
    }

    void inject(SDL_Window* window,uint64_t frame,uint32_t& cursor) const {
        while (cursor<count && events[cursor].frame==frame) {
            const auto& input=events[cursor++];
            SDL_Event e{};
            const auto id=SDL_GetWindowID(window);
            if (input.kind<=2) {
                e.key.type=input.kind==1 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                e.key.down=input.kind==1;
                e.key.scancode=SDL_Scancode(input.code);
                e.key.windowID=id;
            } else if (input.kind==3) {
                e.text.type=SDL_EVENT_TEXT_INPUT;
                e.text.windowID=id;
                e.text.text=input.text;
            } else {
                e.tfinger.type=input.kind==4 ? SDL_EVENT_FINGER_DOWN :
                                input.kind==5 ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_UP;
                e.tfinger.windowID=id;
                e.tfinger.touchID=1;
                e.tfinger.fingerID=1;
                e.tfinger.x=input.x;
                e.tfinger.y=input.y;
                e.tfinger.pressure=input.kind==6 ? 0.f : 1.f;
            }
            if (!SDL_PushEvent(&e)) throw std::runtime_error(SDL_GetError());
        }
    }
};
static_assert(sizeof(WindowOptions)==64);

} // namespace cosmic::player
