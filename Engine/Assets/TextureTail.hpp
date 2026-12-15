#pragma once

#include "SceneCache.hpp"
#include "TextureMips.hpp"
#include <filesystem>

namespace cosmic::cache {

// Sponza stores full-resolution layers in the existing scene file. Load
// the small companion first and seek only the requested detail layers.
struct TextureTail {
    static constexpr uint32_t baseSide = colorSize/4, mapSide = surfaceSize/4;
    struct Record {
        uint64_t baseHash, mapHash, metal;
    };
    std::vector<uint8_t> paint, maps;
    std::vector<Record> records;

    static void bake(const std::filesystem::path& scene, const std::filesystem::path& output);
    static TextureTail load(const std::filesystem::path& scene, const Header& header);
    static void read(const std::filesystem::path& scene, const Header& header, uint32_t layer, Record expected,
                     std::span<uint8_t> color, std::span<uint8_t> surface);
};

} // namespace cosmic::cache
