#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace cosmic::vk {

// Each query marks a change of category. The pass already provides both
// outer boundaries, including the start of fullscreen lighting.
struct LightingMarkers {
    enum class Part : uint8_t { Fullscreen, Unordered, Alpha, Transmission, Backdrop, Pane, Other, Count };
    static constexpr uint32_t capacity=32;
    uint32_t count{};
    size_t step{size_t(-1)};

    void start(size_t index) { step=index; count=0; }
    void reset() { start(size_t(-1)); }
    bool active() const { return step!=size_t(-1); }

    bool enter(Part next) {
        if (!active() || count==capacity || next>=Part::Count) return false;
        const auto current=count ? parts[count-1] : Part::Fullscreen;
        if (next==current) return false;
        // Never charge an unbounded sequence of draws to the last known part.
        if (count==capacity-1) {
            if (current==Part::Other) return false;
            next=Part::Other;
        }
        parts[count++]=next;
        return true;
    }

    auto split(uint64_t origin, uint64_t elapsed, uint64_t mask, std::span<const uint64_t> values) const {
        std::array<uint64_t,size_t(Part::Count)> result{};
        Part part=Part::Fullscreen;
        uint64_t used=0;
        for (uint32_t i=0;i<count && i<values.size();++i) {
            // Overlapping work can report a timestamp behind the last
            // accepted boundary. Keep that boundary, even across a wrap.
            const auto delta=(values[i]-(origin+used))&mask;
            if (delta<=mask/2) {
                const auto ticks=std::min(delta,elapsed-used);
                result[size_t(part)]+=ticks;
                used+=ticks;
            }
            part=parts[i];
        }
        if (!active() || values.size()<count) part=Part::Other;
        result[size_t(part)]+=elapsed-used;
        return result;
    }

private:
    std::array<Part,capacity> parts{};
};

} // namespace cosmic::vk
