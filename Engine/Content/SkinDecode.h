#pragma once

#include "Character.hpp"
#include "Detail.h"

namespace cosmic::content::detail {
struct SkinDecode {
    uint64_t limit{}, used{};
    uint32_t jointCount{};
    std::vector<Influence> weights;

    void charge(uint64_t bytes) {
        require(bytes<=limit-used,"Character motion budget exceeded");
        used+=bytes;
    }
};
} // namespace cosmic::content::detail
