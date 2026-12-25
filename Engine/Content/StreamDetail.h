#pragma once

#include "LevelAssets.hpp"
#include <atomic>

namespace cosmic::content::detail {
struct StreamRange {
    uint64_t offset{}, size{};
    Digest digest;
};

// Zero means unbound. Positive entries are dense, one-based references
// to independently addressable, immutable encoded image pages.
using ImageRefs=std::vector<uint32_t>;
struct ImageDirectory {
    std::vector<StreamRange> pages;
    std::vector<ImageRefs> bindings; // One row per physical material.
};

struct PackLayout {
    uint64_t bytes{};
    Digest digest, prefix;
    std::vector<StreamRange> shapes, layers;
    // The chosen pack version can require an explicit zero length even
    // when every mesh lacks auxiliary vertex data (e.g. compound textures).
    bool channelRows{};
};

// Per-pose costs beyond the mesh page. Every selected GPU skin supplies
// one tangent per row when any of those skins has an authored tangent.
// Additional influences are padded to whole 16-byte words per section.
struct SkinUpload {
    uint32_t rows{},extraWords{};
    bool tangents{},morph{};
    bool animated() const noexcept { return rows || morph; }
};
std::vector<SkinUpload> skinUploads(const Library&,const CharacterMotion*,std::stop_token);

struct StreamPool {
    explicit StreamPool(uint64_t maximum) : limit(maximum) {}
    const uint64_t limit;
    std::atomic<uint64_t> active{}, peak{};
};

inline constexpr uint32_t previousMapCount=24;
struct MaterialLayout {
    bool optics{}, mappings{}, scatter{}, retro{};
    constexpr uint32_t slots() const {
        return !optics ? baseMapCount : retro ? materialMapCount : previousMapCount;
    }
    constexpr uint32_t index(uint32_t wire) const {
        return wire<slots() ? wire : materialMapCount+(wire-slots());
    }
};

struct StreamDirectory {
    StreamDirectory(std::filesystem::path input, scene::AssetCatalog catalog, uint64_t limit)
        : pack(std::move(input)), assets(std::move(catalog)), pool(std::make_shared<StreamPool>(limit)) {}
    const std::filesystem::path pack;
    const scene::AssetCatalog assets;
    const std::shared_ptr<StreamPool> pool;
    PackLayout layout;
    ImageDirectory images;
    std::vector<ImageLight> imageLights;
    std::vector<std::vector<StreamRange>> lightPages;
    std::vector<TextureExpressions> expressions;
    // One dense physical page number per logical asset, in catalog order.
    std::vector<uint32_t> meshPages, materialPages;
    std::vector<uint8_t> topologyPages; // One flag per physical mesh in typed packs.
    std::vector<uint32_t> channelSizes;
    uint32_t channelBytes(uint32_t page) const noexcept {
        return layout.channelRows ? channelSizes[page] : 0;
    }
    bool hasTopologies(uint32_t page) const noexcept {
        return typed && topologyPages[page]!=0;
    }
    std::vector<SkinUpload> skins; // Optional in registered level indexes.
    // Bit ordinal is a catalog offset. These rows store logical IDs, not
    // physical pages, so aliases retain independent material assignments.
    std::vector<std::vector<uint64_t>> levels;
    std::vector<uint64_t> combined;
    uint32_t textureSize{};
    float density{};
    uint64_t opening{};
    uint64_t meshBytes(uint32_t page) const noexcept {
        // Three or four length-prefixed arrays and optionally the chart
        // header, v8 local rate and two more length-prefixed arrays.
        return layout.shapes[page].size-(density ? (scaled ? 32u : 28u) : 12u)-(colored ? 4u : 0u)-(attributes ? 8u : 0u)-(typed ? 4u : 0u)-(layout.channelRows ? 4u : 0u);
    }
    bool profiled{}, extended{}, colored{}, independent{}, scaled{}, native{}, attributes{}, typed{};
    MaterialLayout materialLayout;
    // Mode, optional profile, optional lighting and sampler fields,
    // plus a length for each array, even when lighting is empty.
    uint32_t layerHeader(uint32_t page) const noexcept {
        // V9 adds fifteen scalar factors, four samplers, three words
        // per scalar binding, and one byte count for every source map.
        // V12 and V13 add one mask, ten sampler words, six factor
        // vectors, and ten more lengths or image indices.
        const auto maps=materialLayout.slots();
        const uint32_t extra=materialLayout.optics ? 1u+2u*(maps-baseMapCount)+4u*uint32_t(opticalFactors.size()) : 0u;
        // V16 and V17 include the UV count, 24 affine transforms, each
        // map's bias and gain, and the normal-incidence dissolve factor.
        // V24/25 widen both tables by one socket.
        const uint32_t mapped=materialLayout.mappings ? 2u+8u*maps : 0u;
        const uint32_t properties=uint32_t(materialLayout.scatter)+uint32_t(materialLayout.retro);
        const auto extras=expressions.empty() ? 0u : uint32_t(expressions[page].images());
        if (native) return 72u+4u*(19u+3u*scalarMapCount+baseMapCount+extra+mapped+extras+properties);
        return independent ? 72u : extended ? 68u : profiled ? 32u : 16u;
    }
    uint64_t layerBytes(uint32_t page) const noexcept {
        return layout.layers[page].size-layerHeader(page);
    }
};

std::vector<uint64_t> streamMask(const scene::Document&, const scene::AssetCatalog&,
                                 std::span<const ImageLight>,std::stop_token);
void saveIndexed(const Library&, std::ostream&, std::stop_token, PackLayout&);
uint64_t validateShape(const Geometry&, float, Bounds&, std::stop_token);
} // namespace cosmic::content::detail
