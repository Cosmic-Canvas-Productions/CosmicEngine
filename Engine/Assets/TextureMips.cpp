#include "TextureMips.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace cosmic::mips {
namespace {
struct ColorTables {
    std::array<uint32_t,256> linear;
    std::array<uint8_t,65536> display;
    ColorTables() {
        for (size_t i = 0; i < linear.size(); ++i) {
            const double x = double(i)/255;
            const auto v = x <= .04045 ? x/12.92 : std::pow((x+.055)/1.055,2.4);
            linear[i] = uint32_t(std::lround(65535*v));
        }
        for (size_t i = 0; i < display.size(); ++i) {
            const double x = double(i)/65535;
            const auto v = x <= .0031308 ? 12.92*x : 1.055*std::pow(x,1/2.4)-.055;
            display[i] = uint8_t(std::lround(255*v));
        }
    }
};
}

uint64_t rgbaBytes(uint32_t side) {
    if (!side || side > 65536) throw std::invalid_argument("Invalid material image dimensions");
    return uint64_t(side)*side*4;
}

uint64_t chainBytes(uint32_t side) {
    auto total = rgbaBytes(side);
    while (side > 1) total += rgbaBytes(side >>= 1);
    return total;
}

void reduce(std::span<const uint8_t> source, uint32_t side, std::span<uint8_t> destination,
            uint32_t target, bool srgb) {
    if (source.size() != rgbaBytes(side) || destination.size() != rgbaBytes(target) ||
        !contains(side,target))
        throw std::invalid_argument("Incompatible material mip levels");
    static const ColorTables color;
    // Integer overlap weights preserve every edge texel at odd sizes.
    // Use unit weights on evenly divisible inputs, including power-of-two maps.
    const uint64_t unit = side%target ? target : 1;
    const uint64_t step = uint64_t(side)*unit/target;
    const uint64_t samples = step*step;
    for (uint32_t y = 0; y < target; ++y) {
        for (uint32_t x = 0; x < target; ++x) {
            uint64_t r = 0, g = 0, b = 0, a = 0;
            const auto left=x*step,right=left+step,top=y*step,bottom=top+step;
            for (auto v=top/unit;v*unit<bottom;++v) {
                const auto height=std::min(bottom,(v+1)*unit)-std::max(top,v*unit);
                auto p = source.data()+4*(v*side+left/unit);
                for (auto u=left/unit;u*unit<right;++u,p+=4) {
                    const auto weight=height*(std::min(right,(u+1)*unit)-std::max(left,u*unit));
                    r += weight*(srgb ? color.linear[p[0]] : p[0]);
                    g += weight*(srgb ? color.linear[p[1]] : p[1]);
                    b += weight*(srgb ? color.linear[p[2]] : p[2]);
                    a += weight*p[3];
                }
            }
            auto encode = [&](uint64_t sum) {
                const auto mean = (sum+samples/2)/samples;
                return srgb ? color.display[size_t(mean)] : uint8_t(mean);
            };
            auto dst = destination.data()+4*(size_t(y)*target+x);
            dst[0] = encode(r);
            dst[1] = encode(g);
            dst[2] = encode(b);
            dst[3] = uint8_t((a+samples/2)/samples);
        }
    }
}

// Detect stale, short or damaged material data. Match the cooking host's
// byte order, as in the other local binary caches.
uint64_t fingerprint(std::span<const uint8_t> data) {
    uint64_t hash = 14695981039346656037ull ^ uint64_t(data.size());
    while (data.size() >= 8) {
        uint64_t word;
        std::memcpy(&word,data.data(),8);
        hash = (hash ^ word)*1099511628211ull;
        data = data.subspan(8);
    }
    for (uint8_t b : data) hash = (hash ^ b)*1099511628211ull;
    return hash;
}
} // namespace cosmic::mips
