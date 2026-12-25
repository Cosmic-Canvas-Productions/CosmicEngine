#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>

namespace cosmic {

// Inverse of faceDirection in the environment baker. Direction must be
// nonzero. The result is a clamped texel and its Vulkan cube face.
inline glm::uvec3 cubeAddress(glm::vec3 direction,uint32_t side) {
    const auto a = glm::abs(direction);
    unsigned face;
    glm::vec2 uv;
    if (a.x >= std::max(a.y, a.z)) {
        face = direction.x > 0 ? 0 : 1;
        uv = glm::vec2(face == 0 ? -direction.z : direction.z, -direction.y) / a.x;
    } else if (a.y >= a.z) {
        face = direction.y > 0 ? 2 : 3;
        uv = glm::vec2(direction.x, face == 2 ? direction.z : -direction.z) / a.y;
    } else {
        face = direction.z > 0 ? 4 : 5;
        uv = glm::vec2(face == 4 ? direction.x : -direction.x, -direction.y) / a.z;
    }
    const auto px = glm::min(glm::uvec2((uv * 0.5f + 0.5f) * float(side)), glm::uvec2(side-1));
    return {px,face};
}

} // namespace cosmic
