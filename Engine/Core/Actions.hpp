#pragma once

#include <array>
#include <bit>
#include <bitset>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace cosmic {

// One sample per simulation tick. A pulse records a press AND a release
// between ticks, even when the final state is identical to the last one.
struct ActionSample {
    uint64_t held{}, pulses{};
    bool operator==(const ActionSample&) const = default;
};

struct ActionState {
    uint64_t held{}, pressed{}, released{};
    bool operator==(const ActionState&) const = default;

    static constexpr ActionState advance(uint64_t previous, ActionSample sample) noexcept {
        return {sample.held, (sample.held & ~previous) | sample.pulses,
                (previous & ~sample.held) | sample.pulses};
    }
    constexpr ActionSample sample() const noexcept { return {held,pressed & released}; }

    // Public IDs start at one. An absent binding is different from ID 0.
    static constexpr uint64_t mask(unsigned action) {
        if (action < 1 || action > 64) throw std::invalid_argument("Action ID must be in 1..64");
        return uint64_t{1} << (action-1);
    }
    constexpr bool down(unsigned action) const { return (held & mask(action)) != 0; }
    constexpr bool wentDown(unsigned action) const { return (pressed & mask(action)) != 0; }
    constexpr bool wentUp(unsigned action) const { return (released & mask(action)) != 0; }
};

struct ActionBinding {
    uint16_t source, action;
};

// Device-independent digital mapping. The adapter assigns a different
// source number to each physical control. Changes are latched until a
// fixed update, regardless of render attempts or empty display frames.
class ActionMap final {
public:
    static constexpr unsigned maxSource = 1023;
    ActionMap() = default;
    explicit ActionMap(std::span<const ActionBinding> bindings) { bind(bindings); }

    // Validate before touching live input. A successful rebind neutralizes
    // old controls. The next tick releases any previously published holds.
    void bind(std::span<const ActionBinding> bindings) {
        std::array<uint64_t,maxSource+1> next{};
        for (const auto& pair : bindings) {
            if (!pair.source || pair.source > maxSource) throw std::invalid_argument("Invalid action source");
            const auto mask = ActionState::mask(pair.action);
            if (next[pair.source] & mask) throw std::invalid_argument("Repeated action binding");
            next[pair.source] |= mask;
        }
        mapping = next;
        cancel();
    }
    bool bound(unsigned source) const noexcept {
        return source <= maxSource && mapping[source] != 0;
    }
    bool held(unsigned action) const { return (heldMask & ActionState::mask(action)) != 0; }
    void set(unsigned source, bool down) noexcept {
        if (!bound(source) || sources[source] == down) return;
        sources[source] = down;
        for (auto mask = mapping[source]; mask; mask &= mask-1) {
            const auto i = std::countr_zero(mask);
            const auto bit = uint64_t{1} << i;
            // Another key or device may still hold the same action.
            if (down) {
                if (!active[i]++) {
                    heldMask |= bit;
                    pressed |= bit;
                }
            } else if (!--active[i]) {
                heldMask &= ~bit;
                released |= bit;
            }
        }
    }
    // A logical tap is independent of every physical hold on this action.
    void tap(unsigned action) {
        const auto mask=ActionState::mask(action);
        pressed|=mask;
        released|=mask;
    }
    // Focus loss, minimization or a dropped input queue cancels taps.
    // Re-pressing before the next tick still reports both transitions.
    void cancel() noexcept {
        sources.reset();
        active.fill(0);
        heldMask = pressed = 0;
        released = previous;
    }
    // For paused frames without a step. Keep the final physical state.
    void discardPulses() noexcept { pressed = released = 0; }

    ActionState step() noexcept {
        auto result = ActionState::advance(previous,{heldMask,pressed & released});
        previous = heldMask;
        discardPulses();
        return result;
    }

private:
    std::array<uint64_t,maxSource+1> mapping{};
    std::bitset<maxSource+1> sources;
    std::array<uint16_t,64> active{};
    uint64_t previous{}, heldMask{}, pressed{}, released{};
};

} // namespace cosmic
