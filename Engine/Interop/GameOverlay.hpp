#pragma once

#include <Renderer/Renderer.hpp>
#include <UI/Canvas.hpp>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace cosmic::managed {

// The managed side writes into native storage at the display boundary.
// Counts are capacities on entry and exact lengths on successful return.
struct UiBuffer {
    ui::Command* commands;
    char16_t* text;
    uint32_t count,units,width,height;
};
static_assert(sizeof(UiBuffer)==32 && sizeof(char16_t)==2 && std::is_trivially_copyable_v<ui::Command>);

class GameOverlay final {
public:
    using Read=int32_t (*)(void*,UiBuffer*);

    void read(Read reader,void* context,uint32_t width=1280,uint32_t height=720) {
        auto& dst=reserve();
        // The callback can overwrite a prefix before failing. Never expose
        // a previous frame's lengths over partially written commands.
        count=units=0;
        UiBuffer data{dst.commands.data(),dst.text.data(),maxCommands,maxUnits,width,height};
        if (reader(context,&data)!=0 || data.commands!=dst.commands.data() || data.text!=dst.text.data())
            throw std::runtime_error("Unable to read game UI commands");
        validate(data.count,data.units);
        count=data.count;
        units=data.units;
    }

    // Studio invokes this under its project gate, then releases the gate
    // before rasterizing fonts, allocating GPU resources or waiting on work.
    void assign(const void* commands,uint32_t size,const void* text,uint32_t length) {
        if ((size && !commands) || (length && !text)) throw std::invalid_argument("Missing UI buffers");
        validate(size,length);
        if (size) {
            auto& dst=reserve();
            std::memcpy(dst.commands.data(),commands,size*sizeof(ui::Command));
            if (length) std::memcpy(dst.text.data(),text,length*sizeof(char16_t));
        }
        count=size;
        units=length;
    }

    const ui::Canvas* current() const noexcept { return count ? canvas.get() : nullptr; }
    void attach(View& view,ui::Transfer* transfer=nullptr) {
        view.canvas=nullptr;
        if (!count) return;
        if (!canvas) canvas=std::make_unique<ui::Canvas>();
        frame.emplace(*canvas,ui::Design{},std::span(storage->commands).first(count),
                      std::u16string_view(storage->text.data(),units));
        frame->transfer=transfer;
        view.canvas=&*frame;
    }

private:
    static constexpr uint32_t maxCommands=2048,maxUnits=32768;
    struct Storage {
        std::array<ui::Command,maxCommands> commands;
        std::array<char16_t,maxUnits> text;
    };
    Storage& reserve() {
        if (!storage) storage=std::make_unique_for_overwrite<Storage>();
        return *storage;
    }
    static void validate(uint32_t size,uint32_t length) {
        if (size>maxCommands || length>maxUnits || (!size && length))
            throw std::invalid_argument("Invalid game UI length");
    }
    std::unique_ptr<Storage> storage;
    std::unique_ptr<ui::Canvas> canvas;
    std::optional<ui::Presentation> frame;
    uint32_t count{},units{};
};

} // namespace cosmic::managed
