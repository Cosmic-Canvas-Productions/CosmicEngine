#pragma once
#include <cstdint>
#include <span>

namespace cosmic {

struct PathCapture {
    uint32_t samples{}, seed{}, firstSample{}, subframes{};
};

// Narrow, lossless export path for the renderer's native half/float targets.
// The pixels are pre-exposed scene-linear Rec.709. The fourth component
// carries renderer data, so export only RGB.
void saveLinearEXR(const char* path, uint32_t width, uint32_t height, bool fullPrecision,
                   std::span<const std::byte> rgba, float cameraGain, PathCapture paths);

} // namespace cosmic
