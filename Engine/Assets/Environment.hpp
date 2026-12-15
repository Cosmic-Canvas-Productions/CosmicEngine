#pragma once

#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace cosmic {

// Normalized to unit horizontal illuminance. The cube is mip-major,
// then +X, -X, +Y, -Y, +Z, -Z, with two half pairs per pixel.
struct Environment {
    static constexpr uint32_t side = 512, levels = 10, brdfSide = 128;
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
    } header;
    std::vector<uint32_t> radiance, brdf;

    static Environment uniform();
    static Environment load(const std::filesystem::path& path);
};
static_assert(sizeof(Environment::Header) == 160);

} // namespace cosmic
