#pragma once
#include <Core/AttributeFormat.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace cosmic::content {

// Auxiliary vertex channels retain authored component types, normalization
// and morph deltas. Only COLOR_0 multiplies the standard material. Other
// sets and application-defined semantics are available to mesh consumers.
// Views borrow the geometry and use final, expanded vertex indices.
using attributes::ChannelScalar;

struct VertexChannel {
    static constexpr uint32_t base=UINT32_MAX;
    uint32_t section{}, firstVertex{}, count{}, target=base;
    ChannelScalar scalar{};
    uint32_t rows{}, columns=1;
    bool normalized{};
    std::string_view semantic;
    // Densely packed little-endian components, column major. Original
    // accessor strides and matrix padding are excluded from these bytes.
    std::span<const uint8_t> values;
    uint32_t width() const;
    std::span<const uint8_t> raw(uint32_t vertex) const;
    double component(uint32_t vertex, uint32_t index) const;
};

struct VertexChannels {
    std::vector<uint8_t> storage;
    bool empty() const noexcept { return storage.empty(); }
    // Begin at zero. Advance until the returned view is empty.
    std::optional<VertexChannel> next(size_t& offset) const;
    std::optional<VertexChannel> find(uint32_t section,std::string_view semantic,
                                      uint32_t target=VertexChannel::base) const;
};

} // namespace cosmic::content
