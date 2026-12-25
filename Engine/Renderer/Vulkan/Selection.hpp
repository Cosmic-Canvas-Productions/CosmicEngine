#pragma once

#include <Renderer/Renderer.hpp>

namespace cosmic::vk {

// Apply requirements before ranking. An unsupported adapter must never win
// just because the OS calls it discrete, or it enumerates before another.
constexpr int adapterScore(RayMode requested, int deviceClass, bool compute, bool deferred,
                           bool hardware, bool software) {
    if (requested == RayMode::Hardware && !hardware) return -1;
    if (requested == RayMode::Software && !software) return -1;
    // Automatic can use a raster path. Prefer complete lighting capabilities
    // first, then a discrete GPU, then a compute-capable queue on that GPU.
    return (requested == RayMode::Automatic && hardware ? 16 : 0) +
           (deferred ? 8 : 0) + 2 * deviceClass + int(compute);
}

inline float rasterScale(float requested, bool temporal, AntiAliasing mode) {
    if (!(requested >= .5f && requested <= 1.f))
        throw std::invalid_argument("Render scale must be in [0.5,1]");
    if (requested < 1.f && !temporal) {
        if (mode == AntiAliasing::Automatic) return 1.f;
        throw std::invalid_argument("Render scale below 1 requires deferred temporal AA in a lit view");
    }
    return requested;
}

} // namespace cosmic::vk
