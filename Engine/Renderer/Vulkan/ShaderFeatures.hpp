#pragma once

#include <spirv_reflect.h>
#include <cstddef>
#include <cstdint>
#include <span>

namespace cosmic::vk::features {

// Standard material specialization constants. Other IDs belong to the
// application and must keep their shader defaults.
constexpr uint32_t first = 2701;
constexpr uint32_t count = 12;

inline uint32_t declared(std::span<const uint32_t> code) noexcept {
    // All SpecId decorations precede the first function. Avoid reflecting
    // the (much larger) function bodies during pipeline creation. On an
    // unrecognized module leave validation and the old map to Vulkan.
    constexpr uint32_t all = (1u<<count)-1;
    if (code.size() < 5 || code.front() != SpvMagicNumber) return all;
    uint32_t used = 0;
    for (std::size_t i = 5; i < code.size();) {
        const auto length = code[i] >> 16;
        const auto op = code[i] & 0xffffu;
        if (!length || length > code.size()-i) return all;
        if (op == SpvOpFunction) break;
        if (op == SpvOpDecorate && length == 4 && code[i+2] == SpvDecorationSpecId) {
            const uint32_t bit = code[i+3]-first;
            if (bit < count) used |= 1u<<bit;
        }
        i += length;
    }
    return used;
}

} // namespace cosmic::vk::features
