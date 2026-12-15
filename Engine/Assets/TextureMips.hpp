#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cosmic::mips {

// Average RGB in linear light for an sRGB texture. Alpha, normals XY,
// roughness and material masks are always linear.
void reduce(std::span<const uint8_t> source, uint32_t side, std::span<uint8_t> destination,
            uint32_t target, bool srgb);
uint64_t fingerprint(std::span<const uint8_t> data);
uint64_t rgbaBytes(uint32_t side);
uint64_t chainBytes(uint32_t side);

} // namespace cosmic::mips
