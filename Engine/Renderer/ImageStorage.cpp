#include "ImageStorage.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace cosmic::rg {
namespace {
// Scan in address order, taking the union of all occupied ranges
// during the requested lifetime. The other intervals can be ignored.
bool fit(const ImageBlock& block, std::span<const ImageInterval> images,
         const ImageInterval& image, uint64_t& offset) {
    if (!(image.memoryTypes & block.memoryTypes) || image.bytes > block.bytes) return false;
    offset = 0;
    for (const auto& member : block.placements) {
        const auto& other = images[member.image];
        if (image.last < other.first || other.last < image.first) continue;
        if (offset + image.bytes <= member.offset) break;
        const auto end = member.offset + other.bytes;
        if (end <= offset) continue;
        const uint64_t mask = image.alignment - 1;
        if (end > std::numeric_limits<uint64_t>::max() - mask) return false;
        offset = (end + mask) & ~mask;
        if (offset > block.bytes - image.bytes) return false;
    }
    return true;
}
}

std::vector<ImageBlock> placeImages(std::span<const ImageInterval> images) {
    std::vector<size_t> order(images.size());
    std::iota(order.begin(), order.end(), size_t{0});
    for (const auto& image : images)
        if (!image.bytes || !std::has_single_bit(image.alignment) || !image.memoryTypes ||
            image.first > image.last || image.last == unused)
            throw std::invalid_argument("Invalid transient image requirements");
    // Largest first keeps every block bounded. Start the longer-lived
    // images first at equal size to leave gaps for short-lived targets.
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const auto& x = images[a];
        const auto& y = images[b];
        if (x.bytes != y.bytes) return x.bytes > y.bytes;
        return x.last - x.first > y.last - y.first;
    });

    std::vector<ImageBlock> blocks;
    for (auto index : order) {
        const auto& image = images[index];
        uint64_t offset{};
        // Blocks have non-increasing capacities. Try the smallest fit
        // first so later concurrent images can share the larger blocks.
        auto it = std::find_if(blocks.rbegin(), blocks.rend(), [&](const ImageBlock& block) {
            return fit(block, images, image, offset);
        });
        if (it == blocks.rend()) {
            blocks.push_back({image.bytes, image.alignment, image.memoryTypes, {{index, 0}}});
            continue;
        }
        it->memoryTypes &= image.memoryTypes;
        it->alignment = std::max(it->alignment, image.alignment);
        auto& list = it->placements;
        list.insert(std::ranges::upper_bound(list, offset, {}, &Placement::offset), {index, offset});
    }
    return blocks;
}

} // namespace cosmic::rg
