#pragma once

#include <Core/WorkBatch.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace cosmic::bake {

// Tool-side encoder. Runtime libraries only consume pre-encoded chains.
class BlockEncoder {
public:
    explicit BlockEncoder(unsigned concurrency);
    std::vector<uint8_t> encode(std::span<const uint8_t> rgba, uint32_t side, bool srgb);
private:
    WorkBatch workers;
};

} // namespace cosmic::bake
