#pragma once

#include <Renderer/RenderGraph.hpp>
#include <cstdint>
#include <span>

namespace cosmic::rg {

// A whole optimal image is live at both endpoints. Alignment is a power
// of two, and memoryTypes is the allocator's legal memory type bit mask.
// Callers exclude imported resources and dedicated-only allocations.
struct ImageInterval {
    size_t first{}, last{};
    uint64_t bytes{}, alignment{};
    uint32_t memoryTypes{};
};

struct Placement {
    size_t image{};
    uint64_t offset{};
};

struct ImageBlock {
    uint64_t bytes{}, alignment{};
    uint32_t memoryTypes{};
    std::vector<Placement> placements;
};

// Deterministic suballocation within independently allocatable blocks.
// No block is larger than its largest image. An allocation failure can
// therefore fall back to ordinary per-image allocation for just that block.
std::vector<ImageBlock> placeImages(std::span<const ImageInterval> images);

} // namespace cosmic::rg
