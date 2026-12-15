#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace cosmic::bc7 {

// A chain contains 16-byte blocks in row-major order, largest level
// first. Even the last 2x2 and 1x1 levels use one complete block.
inline uint32_t blocks(uint32_t side) {
    if (!side || side > 65536) throw std::invalid_argument("Invalid BC7 image dimensions");
    return (side+3)/4;
}

inline uint64_t levelBytes(uint32_t side) {
    const uint64_t count = blocks(side);
    return 16*count*count;
}

inline uint64_t chainBytes(uint32_t side) {
    uint64_t bytes = levelBytes(side);
    while (side > 1) bytes += levelBytes(side >>= 1);
    return bytes;
}

struct Region {
    uint64_t offset{}; // Relative to the start of this transfer
    uint32_t level{}, width{}, y{}, height{}; // Texel coordinates
};

struct Transfer {
    std::array<Region,17> regions{};
    uint32_t count{};
    uint64_t bytes{};
};

// Include as many entire block rows as fit. A single upload can finish a
// large level and all remaining mips. At a non-aligned edge Vulkan needs
// the original image extent, not the padded number of texels.
inline Transfer plan(uint32_t side, uint64_t offset, uint64_t budget) {
    Transfer result;
    for (uint32_t mip = 0; side; ++mip, side >>= 1) {
        const auto size = levelBytes(side);
        if (offset >= size) {
            offset -= size;
            continue;
        }
        const uint32_t stride = blocks(side)*16;
        if (offset%stride) throw std::invalid_argument("BC7 offset must start at a block row");
        const auto y = uint32_t(offset/stride)*4;
        const auto rows = std::min((size-offset)/stride,(budget-result.bytes)/stride);
        if (!rows) break;
        result.regions[result.count++] = {result.bytes,mip,side,y,std::min(side-y,uint32_t(rows)*4)};
        result.bytes += rows*stride;
        if (offset+rows*stride < size) break;
        offset = 0;
    }
    if (!result.count) throw std::invalid_argument("BC7 upload outside chain or smaller than a row");
    return result;
}

} // namespace cosmic::bc7
