#pragma once

#include <Assets/Material.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::content::detail {

// Keep repeats signed until the texel is selected. Adding one to a
// small negative coordinate can round it into a different texel.
inline float wrapTextureAxis(float value,TextureSampler::Edge edge) {
    if (!std::isfinite(value)) throw std::invalid_argument("Non-finite material texture coordinate");
    if (edge==TextureSampler::Edge::Repeat) return value-std::trunc(value);
    if (edge==TextureSampler::Edge::Mirror) {
        const auto period=std::abs(value)-2*std::floor(std::abs(value)*.5f);
        return std::min(period,2-period);
    }
    return std::clamp(value,0.f,1.f);
}

inline uint32_t nearestWrappedTexel(float wrapped,uint32_t extent,TextureSampler::Edge edge) {
    // The exact FP32 coordinate times an integer width fits in FP64.
    auto low=int(std::floor(double(wrapped)*extent));
    if (edge==TextureSampler::Edge::Repeat && low<0) low+=int(extent);
    return uint32_t(std::clamp(low,0,int(extent)-1));
}

} // namespace cosmic::content::detail
