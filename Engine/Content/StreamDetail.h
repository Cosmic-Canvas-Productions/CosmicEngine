#pragma once

#include "LevelAssets.hpp"
#include <atomic>

namespace cosmic::content::detail {
struct StreamRange {
    uint64_t offset{}, size{};
    Digest digest;
};

struct PackLayout {
    uint64_t bytes{};
    Digest digest, prefix;
    std::vector<StreamRange> shapes, layers;
};

struct StreamPool {
    explicit StreamPool(uint64_t maximum) : limit(maximum) {}
    const uint64_t limit;
    std::atomic<uint64_t> active{}, peak{};
};

struct StreamDirectory {
    StreamDirectory(std::filesystem::path input, scene::AssetCatalog catalog, uint64_t limit)
        : pack(std::move(input)), assets(std::move(catalog)), pool(std::make_shared<StreamPool>(limit)) {}
    const std::filesystem::path pack;
    const scene::AssetCatalog assets;
    const std::shared_ptr<StreamPool> pool;
    PackLayout layout;
    // One dense physical page number per logical asset, in catalog order.
    std::vector<uint32_t> meshPages, materialPages;
    // Bit ordinal is a catalog offset. These rows store logical IDs, not
    // physical pages, so aliases retain independent material assignments.
    std::vector<std::vector<uint64_t>> levels;
    std::vector<uint64_t> combined;
    uint32_t textureSize{};
    float density{};
    uint64_t opening{};
    uint64_t meshBytes(uint32_t page) const noexcept {
        // Three length-prefixed arrays and optionally the chart header
        // followed by two more length-prefixed arrays.
        return layout.shapes[page].size-(density ? 28u : 12u);
    }
    bool profiled{};
    // Profile and mode fields plus two length-prefixed arrays.
    uint32_t layerHeader() const noexcept { return profiled ? 32u : 16u; }
    uint64_t layerBytes(uint32_t page) const noexcept {
        return layout.layers[page].size-layerHeader();
    }
};

std::vector<uint64_t> streamMask(const scene::Document&, const scene::AssetCatalog&, std::stop_token);
void saveIndexed(const Library&, std::ostream&, std::stop_token, PackLayout&);
uint64_t validateShape(const Geometry&, float, Bounds&, std::stop_token);
} // namespace cosmic::content::detail
