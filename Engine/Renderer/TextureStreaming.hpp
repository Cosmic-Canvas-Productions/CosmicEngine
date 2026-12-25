#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace cosmic {

enum class TextureEncoding { RGBA8, BC7 };
enum class TextureDetail { Coarse, Half, Full };

// Geometry supplies small, always resident RGBA8 versions of every array layer.
// A raw source supplies tightly packed RGBA8 pairs at full detail. A BC7
// source supplies complete chains of 4x4 blocks, largest mip first.
// Pinned layers are read during creation, all others on one background
// thread per library. A read must finish with both spans filled or throw.
// Own the backing data for the source's lifetime, including level changes.
struct TextureSource {
    uint32_t colorSide{}, surfaceSide{};
    uint64_t budgetBytes{}; // All detail texels including coverage, mip chains and replacement slots
    uint32_t bytesPerFrame = 2u << 20;
    std::vector<uint32_t> pinned; // Include every layer used for cutout coverage
    std::function<void(uint32_t,std::span<uint8_t>,std::span<uint8_t>)> read;
    TextureEncoding encoding = TextureEncoding::RGBA8;
    // BC7 pinned slots preserve their exact base-level alpha in a separate
    // uncompressed plane. Supply one byte per color texel in row order.
    std::function<void(uint32_t,std::span<uint8_t>)> readCoverage;

    // Reserve part of budgetBytes for an intermediate array starting at
    // mip 1. Zero preserves full / coarse streaming. Requires both full
    // dimensions to be at least four times the resident dimensions.
    uint64_t halfBudgetBytes{};
    // Optional indexed reads. Half supplies mip 1 (RGBA8) or the complete
    // suffix from mip 1 (BC7). Base supplies only mip 0 (BC7) when adding
    // full detail to an existing half pair. Otherwise read is sufficient.
    std::function<void(uint32_t,std::span<uint8_t>,std::span<uint8_t>)> readHalf, readBase;
    // Omit already-resident authored channels from the working mip pool
    // when a strict budget cannot also hold their duplicate cutout data.
    bool compactNative{};
};

// A positive priority prefetches a layer ahead of ordinary visibility.
// Hints apply to one frame and are combined across all submitted cameras.
struct TextureHint {
    uint32_t layer{};
    float priority = 1;
};

struct TextureStats {
    uint32_t layers{}, slots{}, capacity{}, pinned{}, resident{}, wanted{}, missing{}, failed{};
    bool streaming{}, loading{};
    TextureEncoding encoding{};
    uint64_t coverageBytes{}; // Included in detailBytes
    uint64_t fallbackBytes{}, detailBytes{}, bytesInFlight{}, bytesUploaded{};
    uint64_t revision{}, promotions{}, evictions{}, cancelled{};
    std::string lastError;
    bool feedback{}; // GPU visibility feedback available on this renderer.
    uint64_t feedbackViews{}, feedbackSamples{};
    double visibleWeight{}, residentWeight{}; // Most recent selection, before streaming a new pair.
    // slots, capacity, resident and residentWeight describe the full pool.
    // wanted and missing count all selected pairs at their target tier.
    uint32_t halfSlots{}, halfCapacity{}, halfResident{}, halfWanted{};
    uint64_t halfBytes{}, bytesCopied{}, upgrades{}, downgrades{};
    double halfWeight{}; // Excludes every pair counted in residentWeight.
    uint64_t previews{}; // Cumulative number of temporary half pairs published ahead of mip 0.
};

} // namespace cosmic
