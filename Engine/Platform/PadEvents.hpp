#pragma once

#include <Interop/PhysicalEvent.h>
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>

namespace cosmic::managed {

// Both hosts retain connected devices and consume the same SDL button and axis events.
// Reconcile snapshots after draining each event batch to recover holds on focus gain,
// device remaps and queue loss without losing taps between snapshots.
class PadEvents final {
    static_assert(SDL_GAMEPAD_BUTTON_COUNT<=32 && SDL_GAMEPAD_AXIS_COUNT==6);
    struct Device {
        SDL_Gamepad* handle{};
        SDL_JoystickID id{};
        uint32_t buttons{};
        std::array<int16_t,SDL_GAMEPAD_AXIS_COUNT> axes{};
        void close() noexcept {
            if (handle) SDL_CloseGamepad(handle);
            *this={};
        }
        void reset() noexcept { buttons=0; axes.fill(0); }
    };
    std::array<Device,8> devices{};
    uint64_t nextSearch{};

    Device* find(SDL_JoystickID id) noexcept {
        if (id) for (auto& device:devices) if (device.id==id) return &device;
        return nullptr;
    }
    template<class Send> void add(SDL_JoystickID id,Send& send) {
        if (!id || find(id)) return;
        for (auto& device:devices) if (!device.handle) {
            device.handle=SDL_OpenGamepad(id);
            if (device.handle) {
                device.id=id;
                send(CosmicPhysicalEvent{CosmicEventConnect,id});
            }
            return;
        }
    }
    template<class Send> void remove(Device& device,Send& send) {
        auto id=device.id;
        device.close();
        nextSearch=0;
        send(CosmicPhysicalEvent{CosmicEventDisconnect,id});
    }
    template<class Send> static void button(Device& device,uint32_t code,bool down,Send& send) {
        if (code>=SDL_GAMEPAD_BUTTON_COUNT) return;
        const auto mask=uint32_t{1}<<code;
        if (((device.buttons&mask)!=0)==down) return;
        device.buttons^=mask;
        send(CosmicPhysicalEvent{CosmicEventPadButton,device.id,code,down ? 1 : 0});
    }
    template<class Send> static void axis(Device& device,uint32_t code,int16_t value,Send& send) {
        if (code>=device.axes.size() || device.axes[code]==value) return;
        device.axes[code]=value;
        send(CosmicPhysicalEvent{CosmicEventPadAxis,device.id,code,value});
    }
public:
    PadEvents()=default;
    PadEvents(const PadEvents&)=delete;
    PadEvents& operator=(const PadEvents&)=delete;
    ~PadEvents() { close(); }
    void close() noexcept { for (auto& device:devices) device.close(); nextSearch=0; }
    void reset() noexcept { for (auto& device:devices) device.reset(); nextSearch=0; }
    unsigned count() const noexcept {
        unsigned connected=0;
        for (const auto& device:devices) if (device.id) ++connected;
        return connected;
    }
    template<class Send> void receive(const SDL_Event& event,Send& send) {
        switch (event.type) {
        case SDL_EVENT_GAMEPAD_ADDED:
            add(event.gdevice.which,send);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (auto* device=find(event.gdevice.which)) remove(*device,send);
            break;
        case SDL_EVENT_GAMEPAD_REMAPPED:
            if (auto* device=find(event.gdevice.which)) {
                send(CosmicPhysicalEvent{CosmicEventDisconnect,device->id});
                device->reset();
                send(CosmicPhysicalEvent{CosmicEventConnect,device->id});
            }
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (auto* device=find(event.gaxis.which)) axis(*device,event.gaxis.axis,event.gaxis.value,send);
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (auto* device=find(event.gbutton.which)) button(*device,event.gbutton.button,event.gbutton.down,send);
            break;
        }
    }
    template<class Send> void reconcile(Send& send,bool renew=false) {
        for (auto& device:devices) if (device.handle && !SDL_GamepadConnected(device.handle)) remove(device,send);
        if (renew) {
            reset();
            for (auto& device:devices) if (device.handle) send(CosmicPhysicalEvent{CosmicEventConnect,device.id});
        }
        // SDL_GetGamepads allocates. Use hotplug events plus a bounded fallback poll.
        if (SDL_GetTicks()>=nextSearch) {
            nextSearch=SDL_GetTicks()+250;
            int count{};
            auto* pads=SDL_GetGamepads(&count);
            for (int i=0;pads && i<count;++i) add(pads[i],send);
            SDL_free(pads);
        }
        for (auto& device:devices) if (device.handle) {
            for (uint32_t i=0;i<SDL_GAMEPAD_BUTTON_COUNT;++i)
                button(device,i,SDL_GetGamepadButton(device.handle,SDL_GamepadButton(i)),send);
            for (uint32_t i=0;i<SDL_GAMEPAD_AXIS_COUNT;++i)
                axis(device,i,SDL_GetGamepadAxis(device.handle,SDL_GamepadAxis(i)),send);
        }
    }
};
} // namespace cosmic::managed
