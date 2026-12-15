#pragma once

#include "Garden.hpp"
#include "DecorationMaps.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>

namespace sponza::garden {
using glm::vec2;
using glm::vec3;
using glm::vec4;
inline constexpr float pi = std::numbers::pi_v<float>;
inline constexpr float tau = 2*pi;
inline constexpr vec3 up{0,1,0};

struct Palette {
    uint32_t solid, foliage;
};
Palette materials(DecorationScene& scene, float thickness);

struct Random {
    uint32_t state;
    uint32_t next() {
        state = state*747796405u + 2891336453u;
        uint32_t x = ((state >> ((state >> 28u)+4u)) ^ state) * 277803737u;
        return (x >> 22u) ^ x;
    }
    float range(float lo, float hi) { return lo + (hi-lo)*float(next()>>8)*(1.f/16777216.f); }
    bool chance(float p) { return range(0,1) < p; }
    vec3 drift(float r) { return {range(-r,r),range(-r,r),range(-r,r)}; }
};

inline vec3 horizontal(float azimuth) { return {std::cos(azimuth),0,std::sin(azimuth)}; }
inline vec3 unit(vec3 v, vec3 fallback) {
    return glm::dot(v,v) < 1e-14f ? fallback : glm::normalize(v);
}

struct Flex;
struct Part {
    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<cosmic::SkinWeights> weights;
    void attach(size_t first, cosmic::SkinWeights binding);
    void attach(size_t first, Flex segment, uint32_t columns);
    uint32_t vertex(vec3 p, vec3 n, uint32_t tile, vec2 uv);
    void triangle(uint32_t a, uint32_t b, uint32_t c);
    void stitch(uint32_t first, uint32_t width, uint32_t rows);
    // Paths store position and radius. Lathe profiles store radius and height.
    void branch(std::span<const vec4> path, uint32_t sides, Finish tile);
    void ceramic(std::span<const vec2> profile, Finish tile, float relief = 0);
    void round(vec3 center, vec3 radii, Finish tile, uint32_t sides);
    void blade(vec3 root, vec3 axis, vec3 facing, float width, float bend,
               float twist, uint32_t tile, bool ivy = false);
    cosmic::Bounds append(DecorationScene& scene, uint32_t slot) const;
};

// The two influences meet across the middle half of the segment.
struct Flex {
    uint32_t base{}, tip{};
    cosmic::SkinWeights at(float t) const;
};

struct Plant {
    Plant(uint32_t seed, bool animate) : random{seed} {
        if (animate) joints.emplace_back(); // fixed root
    }
    Random random;
    Part solid, foliage;
    std::vector<PlantJoint> joints;

    uint32_t joint(Growth kind, cosmic::SkinWeights parent, vec3 origin, vec3 axis,
                   float compliance, vec3 normal = {});
    Flex segment(Growth kind, cosmic::SkinWeights parent, vec3 root, vec3 center, vec3 axis,
                 float compliance, vec3 normal = {});
    void blade(cosmic::SkinWeights parent, vec3 root, vec3 axis, vec3 facing, float width,
               float bend, float twist, uint32_t tile, bool ivy = false);
    uint32_t append(DecorationScene& scene) const;
    void bind(PlantBindings& animation, const cosmic::MeshAsset& mesh, glm::mat4 world) const;
};

} // namespace sponza::garden
