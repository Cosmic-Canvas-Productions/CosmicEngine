#pragma once

#include <glm/glm.hpp>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace cosmic {

// Mip-major cube, then +X, -X, +Y, -Y, +Z, -Z. V3 is a normalized
// panorama in RGBA16F. V4 preserves the complete authored RGBA32F
// mip chain and source transform. Both store their material response.
struct Environment {
    static constexpr uint32_t side = 512, levels = 10, brdfSide = 128;
    static constexpr uint32_t maxFaceSize=8192, maxLevels=std::bit_width(maxFaceSize);
    static constexpr size_t cubeWords = 6 * 2 * (4 * side * side - 1) / 3;
    // RGBA16F directional loss and Schlick bias, plus both hemispherical means.
    // The second 128 rows hold projected fiber area, directional
    // sheen albedo and their hemispherical means.
    static constexpr uint32_t brdfHeight = 2 * brdfSide;
    static constexpr size_t brdfWords = 2 * brdfSide * brdfHeight;
    struct Header {
        std::array<char, 8> version{'C','O','S','I','B','L',3,0};
        uint32_t faceSize = side, integrationSize = brdfSide;
        std::array<glm::vec4, 9> diffuse{};
        // V3 ends after the diffuse coefficients. V4 carries the author's
        // complete prefiltered mip sequence, orientation and multiplier.
        uint32_t mipCount=levels;
        float intensity=1;
        glm::vec4 rotation{0,0,0,1}; // unit quaternion, local to world, XYZW
        static constexpr std::array<char,8> authoredVersion{'C','O','S','I','B','L',4,0};
        bool authored() const noexcept { return version==authoredVersion; }
        uint32_t wordsPerPixel() const noexcept { return authored() ? 4u : 2u; }
        size_t radianceWords() const {
            if ((!authored() && (version!=Header{}.version || faceSize!=side || mipCount!=levels ||
                    intensity!=1 || rotation!=glm::vec4(0,0,0,1))) ||
                integrationSize!=brdfSide || !std::has_single_bit(faceSize) || faceSize>maxFaceSize ||
                !mipCount || mipCount>uint32_t(std::bit_width(faceSize)) ||
                !(intensity>=0 && std::isfinite(intensity)) ||
                !(std::abs(glm::dot(rotation,rotation)-1.f)<.00001f))
                throw std::invalid_argument("Invalid environment layout");
            for (auto v:diffuse)
                for (int i=0;i<4;++i)
                    if (!std::isfinite(v[i])) throw std::invalid_argument("Non-finite sky lighting coefficients");
            size_t pixels=0;
            for (uint32_t mip=0;mip<mipCount;++mip) {
                const size_t width=faceSize>>mip;
                pixels+=width*width;
            }
            return pixels*6*wordsPerPixel();
        }
    } header;
    static constexpr size_t legacyBytes=offsetof(Header,mipCount);
    std::vector<uint32_t> radiance, brdf;

    void validate() const {
        if (radiance.size()!=header.radianceWords() || brdf.size()!=brdfWords)
            throw std::invalid_argument("Invalid environment images");
        const auto half=[](const auto& data) {
            for (const auto word : data)
                if ((word&0x7c00u)==0x7c00u || (word&0x7c000000u)==0x7c000000u)
                    throw std::invalid_argument("Non-finite environment texture");
        };
        if (header.authored()) {
            for (auto bits:radiance) {
                const auto v=std::bit_cast<float>(bits);
                if (!(v>=0 && std::isfinite(v) && std::isfinite(v*header.intensity)))
                    throw std::invalid_argument("Invalid environment radiance");
            }
        } else half(radiance);
        half(brdf);
    }

    static Environment withResponse();
    static Environment uniform();
    static Environment load(const std::filesystem::path& path);
};
static_assert(Environment::legacyBytes==160 && sizeof(Environment::Header)==184);

} // namespace cosmic
