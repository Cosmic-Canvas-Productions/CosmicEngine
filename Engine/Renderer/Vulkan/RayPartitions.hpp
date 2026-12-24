#pragma once

#include <Renderer/Renderer.hpp>
#include <bitset>

namespace cosmic::vk {

// Hardware ray queries can enter a large mostly empty primitive from
// many directions. Give its disconnected regions tighter instance bounds
// without copying vertices, changing triangle order or splitting a draw.
class RayPartitions {
    static constexpr uint32_t maxExtraMeshes = 512;
public:
    static RayPartitions plan(const Geometry& source);
    // All parts of one primitive share a decision, even hidden copies.
    // Two entries per extra mesh cover the worst case of two-way splits.
    struct Selection {
        uint32_t extra{};
        std::bitset<2*maxExtraMeshes> excluded;
        // Reserve slots for the ordinary packets and the selected splits.
        uint32_t capacity(uint32_t packets, uint64_t limit) const;
    };
    Selection select(std::span<const Draw> draws, uint64_t limit) const;
    std::span<const MeshRange> parts(const Draw& draw, const Selection& selection) const;

private:
    std::span<const MeshRange> pieces(const Draw& draw) const;
    std::vector<uint32_t> offsets;
    std::vector<MeshRange> ranges;
};

} // namespace cosmic::vk
