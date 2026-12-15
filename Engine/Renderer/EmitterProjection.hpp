#pragma once

#include <Renderer/Renderer.hpp>

namespace cosmic {

// The non-tracing backend integrates close reflectors against the
// emitting geometry alone. Nodes follow the original triangle array in
// the same storage binding. All addresses are absolute 48-byte records.
struct EmitterNode {
    glm::vec3 lower{};
    uint32_t escape{};
    glm::vec3 upper{};
    uint32_t count{};
    glm::uvec4 faces{};
};
static_assert(sizeof(EmitterNode) == sizeof(LightTriangle) && offsetof(EmitterNode,escape) == 12 &&
              offsetof(EmitterNode,count) == 28 && offsetof(EmitterNode,faces) == 32);

// For unoccluded mesh lighting only. One area centroid per planar group,
// followed by the residual centroid and directional projected-area fit.
// All offsets are relative to the source center, in meters.
struct EmitterProjection {
    glm::vec4 x{}, y{}, z{}, tail{};
    glm::vec4 linear{};
    glm::vec3 diagonal{};
    uint32_t firstNode{};
    glm::vec3 mixed{};
    uint32_t endNode{};

    void accelerate(EmitterRange mesh, std::span<const LightTriangle> triangles,
                    std::vector<EmitterNode>& nodes);

    bool valid() const { return tail.w > 0; }
    float residualArea(glm::vec3 direction) const;
    // The full validated light triangle array and the source's range into it.
    static EmitterProjection fit(const PointLight& light, std::span<const LightTriangle> triangles);
};
static_assert(sizeof(EmitterProjection) == 112 && offsetof(EmitterProjection,tail) == 48 &&
              offsetof(EmitterProjection,firstNode) == 92 && offsetof(EmitterProjection,mixed) == 96 &&
              offsetof(EmitterProjection,endNode) == 108);

} // namespace cosmic
