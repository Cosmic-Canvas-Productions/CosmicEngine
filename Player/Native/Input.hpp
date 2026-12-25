#pragma once

#include <Interop/ScriptABI.h>
#include <Platform/PadEvents.hpp>
#include <stdexcept>

namespace cosmic::player {

struct InputDriver {
    void* context{};
    int32_t (*submit)(void*,const CosmicPhysicalEvent*,uint64_t,CosmicTickInput*){};
    uint32_t spaceBound{}, holdFrames{};
};
static_assert(sizeof(InputDriver)==24);

// Map SDL events to a small, version-independent boundary. Mouse positions are
// in the same drawable pixels used by the overlay and its hit test. Only the
// application main thread enters a managed input callback.
class Input final {
    const InputDriver& driver;
    SDL_Window* window;
    managed::PadEvents pads;
    bool renew{true};
    bool touching{},mouseDown{};
    SDL_TouchID device{};
    SDL_FingerID finger{};

    int send(const CosmicPhysicalEvent& event) const {
        const auto result=driver.submit(driver.context,&event,0,nullptr);
        if (result<0) throw std::runtime_error("Managed input event failed");
        return result;
    }

    int pointer(CosmicPhysicalEvent event) const {
        int w{},h{},pw{},ph{};
        if (SDL_GetWindowSize(window,&w,&h) && SDL_GetWindowSizeInPixels(window,&pw,&ph) &&
            w>0 && h>0 && pw>0 && ph>0) {
            event.x*=float(pw)/float(w);
            event.y*=float(ph)/float(h);
            event.dx*=float(pw)/float(w);
            event.dy*=float(ph)/float(h);
            event.width=uint32_t(pw);
            event.height=uint32_t(ph);
        }
        // Never lose a release because the drawable briefly reported zero size.
        return send(event);
    }
public:
    Input(const InputDriver& input,SDL_Window* target):driver(input),window(target) {}
    void cancel() {
        renew=true;
        touching=mouseDown=false;
        send({CosmicEventCancel});
    }
    void discardPulses() const { send({CosmicEventPause}); }
    void reconcile() {
        if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
        auto publish=[this](const CosmicPhysicalEvent& event) { send(event); };
        pads.reconcile(publish,renew);
        renew=false;
    }
    int receive(const SDL_Event& event) {
        auto publish=[this](const CosmicPhysicalEvent& input) { send(input); };
        switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            return send({CosmicEventKey,0,uint32_t(event.key.scancode),event.key.down ? 1 : 0});
        // Only the first contact owns the primary pointer. An actual
        // mouse and emulated SDL touch/mouse pairs must never double fire.
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_CANCELED:
        case SDL_EVENT_FINGER_UP: {
            const auto& t=event.tfinger;
            if (t.touchID==SDL_MOUSE_TOUCHID || mouseDown) return 0;
            const bool start=t.type==SDL_EVENT_FINGER_DOWN;
            if (start) {
                if (touching) return 0;
                touching=true;
                device=t.touchID;
                finger=t.fingerID;
            } else if (!touching || device!=t.touchID || finger!=t.fingerID) return 0;
            const bool motion=t.type==SDL_EVENT_FINGER_MOTION;
            if (!start && !motion) touching=false;
            int w{},h{};
            SDL_GetWindowSize(window,&w,&h);
            const float width=float(w),height=float(h);
            if (motion) return pointer({CosmicEventMotion,0,0,0,t.x*width,t.y*height,t.dx*width,t.dy*height});
            return pointer({CosmicEventButton,0,SDL_BUTTON_LEFT,start ? 1 : 0,t.x*width,t.y*height});
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.which==SDL_TOUCH_MOUSEID || touching) return 0;
            if (event.button.button==SDL_BUTTON_LEFT) mouseDown=event.button.down;
            return pointer({CosmicEventButton,0,event.button.button,event.button.down ? 1 : 0,event.button.x,event.button.y});
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.which==SDL_TOUCH_MOUSEID || touching) return 0;
            return pointer({CosmicEventMotion,0,0,0,event.motion.x,event.motion.y,event.motion.xrel,event.motion.yrel});
        case SDL_EVENT_MOUSE_WHEEL: {
            const float sign=event.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -1.f : 1.f;
            return send({CosmicEventWheel,0,0,0,sign*event.wheel.x,sign*event.wheel.y});
        }
        case SDL_EVENT_TEXT_INPUT:
            return send({.kind=CosmicEventText,.text=event.text.text});
        default:
            pads.receive(event,publish);
            return 0;
        }
    }
    void step(uint64_t tick,CosmicTickInput& compact) const {
        if (driver.submit(driver.context,nullptr,tick,&compact))
            throw std::runtime_error("Managed input step failed");
    }
};
} // namespace cosmic::player
