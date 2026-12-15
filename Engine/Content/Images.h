#pragma once

#include <cstdint>
#include <memory_resource>
#include <span>
#include <stop_token>

namespace cosmic::content::detail {
void decodeTexture(std::span<const uint8_t> source, std::span<uint8_t> rgba, uint32_t side,
                   bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop);
} // namespace cosmic::content::detail

