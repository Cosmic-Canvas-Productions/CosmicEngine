#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace cosmic::vk {

// A transfer may end anywhere between rows, including inside the first
// layer. The two cursors advance only after the queue accepts the batch.
// Keep both bytes and command count bounded for very large and tiny maps.
struct TextureCopyPlan {
    enum class Array { Color, Surface, Lighting };
    struct Chunk {
        Array target{};
        uint32_t layer{},side{},row{},rows{};
        uint64_t bytes() const noexcept { return uint64_t(side)*rows*4; }
        uint64_t offset() const noexcept { return (uint64_t(layer)*side+row)*side*4; }
    };
    std::array<Chunk,32> chunks{};
    uint32_t count{},nextRow{};
    uint64_t bytes{},nextLayer{};

    TextureCopyPlan(uint32_t layers,uint32_t lightingCount,uint32_t colorSide,uint32_t surfaceSide,
                    uint32_t lightingSide,uint64_t cursor,uint32_t row,uint64_t budget)
        : nextRow(row),nextLayer(cursor) {
        const auto lit=2ull*layers;
        if (!layers || cursor>lit+lightingCount || (cursor==lit+lightingCount && row))
            throw std::invalid_argument("Invalid texture transfer cursor");
        while (nextLayer<lit+lightingCount && count<chunks.size()) {
            const bool extra=nextLayer>=lit,color=nextLayer<layers;
            const auto side=extra ? lightingSide : color ? colorSide : surfaceSide;
            if (nextRow>=side) throw std::invalid_argument("Invalid texture transfer row");
            const auto remaining=(budget-bytes)/(4ull*side);
            const auto rows=uint32_t(std::min<uint64_t>(side-nextRow,remaining));
            if (!rows) break;
            auto& part=chunks[count++];
            part={extra ? Array::Lighting : color ? Array::Color : Array::Surface,
                  uint32_t(extra ? nextLayer-lit : nextLayer%layers),side,nextRow,rows};
            bytes+=part.bytes();
            nextRow+=rows;
            if (nextRow==side) {
                ++nextLayer;
                nextRow=0;
            }
        }
    }
};

} // namespace cosmic::vk
