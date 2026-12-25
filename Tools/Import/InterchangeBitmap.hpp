#pragma once

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <vector>

namespace cosmic::authoring {

// Non-glTF raster inputs are decoded only in the interchange tool. The
// artist's bytes stay in the original-model archive. The editable document
// gets a lossless, top-left RGBA image at the same dimensions.
struct InterchangeBitmap {
    std::unique_ptr<uint8_t,void(*)(void*)> data{nullptr,std::free};
    // Only one storage representation is populated. A 10-bit component
    // must not be reduced to eight bits on its way into the material.
    std::vector<uint16_t> wide;
    uint32_t width{},height{};
    bool transparent{};
    std::span<const uint8_t> rgba() const { return {data.get(),data ? size_t(width)*height*4 : 0}; }
};

InterchangeBitmap readBitmap(std::span<const uint8_t> source);

} // namespace cosmic::authoring
