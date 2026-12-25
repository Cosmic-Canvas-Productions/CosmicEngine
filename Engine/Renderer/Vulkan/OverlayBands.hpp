#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>

namespace cosmic::vk {

// A close transparent surface can run the ray-query overlay on the
// entire image. Split long draws on derivative-quad boundaries. Keep
// the original viewport and draw arguments so that interpolation,
// primitive IDs and sample locations are unchanged.
struct OverlayBands {
    static constexpr uint32_t targetPixels = 65536;
    uint32_t firstEnd{}, end{}, step{};

    constexpr explicit operator bool() const { return firstEnd != 0; }

    static constexpr bool candidate(VkExtent2D extent, uint32_t indices) {
        return extent.height > 2 && uint64_t(extent.width) * extent.height > std::max(targetPixels,indices);
    }

    // The projected box is an estimate, never a clip rectangle. Raise
    // the budget with index count to limit repeated vertex processing.
    // The packed coordinates come from visibility::overlayRegion.
    static constexpr OverlayBands plan(VkExtent2D extent, uint32_t region, uint32_t indices) {
        if (!candidate(extent,indices)) return {};
        const auto pixel = [&](uint32_t shift, uint32_t size, uint32_t rounding) {
            return uint32_t((uint64_t((region >> shift) & 255u) * size + rounding) / 255u);
        };
        const auto left = pixel(0,extent.width,0), right = pixel(16,extent.width,254);
        const auto top = pixel(8,extent.height,0) & ~1u;
        const auto bottom = std::min(extent.height, (pixel(24,extent.height,254) + 1u) & ~1u);
        if (right <= left || bottom <= top) return {};
        const auto rows = std::max(2u,(std::max(targetPixels,indices) / (right - left)) & ~1u);
        if (rows >= bottom - top) return {};
        return {top + rows,bottom,rows};
    }

    // Include all pixels outside the estimate in the first and last
    // scissors. Even an inaccurate box cannot remove or duplicate a pixel.
    constexpr void visit(VkExtent2D extent, auto issue) const {
        uint32_t first = 0;
        for (auto y = firstEnd; y < end; y += step) {
            issue(VkRect2D{{0,int32_t(first)},{extent.width,y - first}});
            first = y;
        }
        issue(VkRect2D{{0,int32_t(first)},{extent.width,extent.height - first}});
    }
};

} // namespace cosmic::vk
