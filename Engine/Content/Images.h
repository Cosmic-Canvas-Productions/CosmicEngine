#pragma once

#include <Assets/Material.hpp>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <stop_token>
#include <utility>

namespace cosmic::content::detail {
inline constexpr uint32_t maxTextureSide=16384;
inline constexpr size_t maxTexturePixels=size_t(64)<<20;
// RGBA16 plus the decoder's initial estimate of one filter byte per row.
inline constexpr size_t maxImagePlane=8*maxTexturePixels+maxTextureSide;
// Both axes halve until one reaches 1. Bound the largest linear RGBA32F
// chain by 4/3 of the base, then allow the single-axis tail and DX10 header.
// Round up to whole MiB. Keep in sync with Studio GraphMap.
inline constexpr size_t maxImageMiB=(16*(maxTexturePixels*4/3+2*maxTextureSide)+148+(1u<<20)-1)>>20;
inline constexpr size_t maxImage=maxImageMiB<<20;

// Values cross the Studio native metadata boundary. Append new formats.
enum class TextureFormat : uint32_t { Unknown, Png, Jpeg, WebP, Ktx2, Dds };
TextureFormat textureFormat(std::span<const uint8_t> source) noexcept;
std::pair<uint32_t,uint32_t> textureExtent(std::span<const uint8_t> source, std::stop_token stop);
// A two-channel normal stores the tangent X and Y. Other bindings of
// the same image must keep its ordinary red-green data interpretation.
// If the decoder places the only authored sample in one channel, an
// interchange scalar map can select it without treating zero-filled
// channels as additional color data. Replicated luminance stays RGB.
enum class ImageComponent : uint8_t { Unspecified, Red, Alpha };
struct ImageLayout {
    bool wide{},redGreen{};
    ImageComponent single{};
    FloatTexture floating{};
    // Signed two-channel data is read as a pair. A tangent-space
    // normal needs the reconstructed third component before filtering.
    FloatTexture storage(bool normal) const noexcept {
        return normal && floating==FloatTexture::Rg32 ? FloatTexture::Rgba32 : floating;
    }
};
ImageLayout imageLayout(std::span<const uint8_t> source);
bool wideImage(std::span<const uint8_t> source);
bool hasTransparentPixels(std::span<const uint8_t> source);
// Decode one prefiltered environment face at its original resolution.
// Destination holds row-major linear RGB in Vulkan cube addressing.
void decodeSkyFace(std::span<const uint8_t> source,uint32_t side,std::span<float> rgb,std::stop_token stop);
void nativeMipChain(std::span<const uint8_t> source, uint32_t width, uint32_t height,
                    bool color, bool coverage, TextureSampler sampler, std::span<uint8_t> chain,bool normal=false,
                    std::pmr::memory_resource& scratch=*std::pmr::new_delete_resource());
// Empty destination with side zero validates the entire encoded image.
void decodeTexture(std::span<const uint8_t> source, std::span<uint8_t> rgba, uint32_t side,
                   bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                   TextureSampler sampler={},bool normal=false);
// Native dimensions with the identity mapping return exact 16-bit samples.
// Additional file operands may carry a row-major two-by-three affine.
void decodeTexture16(std::span<const uint8_t> source, std::span<uint16_t> rgba, uint32_t width, uint32_t height,
                     bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                     TextureSampler sampler={},std::span<const float> affine={},bool normal=false);
// Linear output for extended-range textures and graph evaluation. Color
// slots apply the sRGB transfer only to normalized source channels.
void decodeTextureFloat(std::span<const uint8_t> source, std::span<float> rgba, uint32_t width, uint32_t height,
                        bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop,
                        TextureSampler sampler={},std::span<const float> affine={},bool normal=false);
} // namespace cosmic::content::detail

