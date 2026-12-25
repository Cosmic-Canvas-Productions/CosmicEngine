#pragma once

#include <Scene/Document.hpp>
#include <cstdint>

namespace cosmic::content {

// GPU budget for full color/surface mip chains. A project that fits the
// budget stays resident. Zero selects an adaptive 256 MiB target, expanded
// for exact cutout and emission data plus one active and one replacement
// slot. A nonzero target is strict. UINT64_MAX always keeps full layers.
// Resident mips and auxiliary emission/occlusion arrays are separate.
struct TexturePolicy {
    uint64_t detailBytes{};
    uint32_t bytesPerFrame=2u<<20;
    uint32_t residentSide=128;

    static TexturePolicy from(const scene::EnvironmentSettings& settings) noexcept {
        TexturePolicy policy;
        policy.detailBytes=uint64_t(settings.textureMiB)<<20;
        if (settings.textureUploadKiB) policy.bytesPerFrame=settings.textureUploadKiB<<10;
        if (settings.residentTextureSide) policy.residentSide=settings.residentTextureSide;
        return policy;
    }
    bool operator==(const TexturePolicy&) const = default;
};

} // namespace cosmic::content
