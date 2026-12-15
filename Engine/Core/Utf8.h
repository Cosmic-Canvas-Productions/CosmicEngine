#pragma once

#include <cstdint>
#include <string_view>

namespace cosmic {

// Reject embedded nulls and overlong, truncated or non-scalar UTF-8.
inline bool validUtf8(std::string_view name) {
    for (size_t i = 0; i < name.size();) {
        const auto first = uint8_t(name[i++]);
        if (first == 0) return false;
        if (first < 0x80) continue;
        if (first < 0xc2 || first > 0xf4) return false;
        const size_t tails = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (name.size()-i < tails) return false;
        const auto second = uint8_t(name[i]);
        // Exclude overlong sequences, surrogates and values above U+10FFFF.
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second > 0x9f) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second > 0x8f)) return false;
        for (size_t n = 0; n < tails; ++n)
            if ((uint8_t(name[i++]) & 0xc0) != 0x80) return false;
    }
    return true;
}

} // namespace cosmic
