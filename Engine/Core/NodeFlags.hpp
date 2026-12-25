#pragma once

#include <cstdint>

namespace cosmic::nodeState {

// The fourth bit is an inheritance rule on the current node. It never
// becomes an effective restriction passed to a child.
inline constexpr uint8_t hidden=1, unselectable=2, unhoverable=4;
inline constexpr uint8_t independentVisibility=8;
inline constexpr uint8_t restrictions=hidden|unselectable|unhoverable;
inline constexpr uint8_t authored=restrictions|independentVisibility;

constexpr uint8_t resolve(uint8_t local,uint8_t parent) noexcept {
    const auto inherited=(local&independentVisibility) ? parent&~hidden : parent;
    return uint8_t((local|inherited)&restrictions);
}

} // namespace cosmic::nodeState
