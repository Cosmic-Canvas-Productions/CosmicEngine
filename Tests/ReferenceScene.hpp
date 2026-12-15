#pragma once
#include "../Samples/Renderer/Sponza.hpp"
#include <Renderer/Visibility.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace cosmic::test {
using glm::vec3;
using glm::vec4;

// Independent, two-sided triangle reference for finite-radius diffuse
// visibility. This test never reads the raster depth or normal buffers.
struct Triangle {
    vec3 a, b, c;
    uint32_t packet, triangle;
    bool casts;
};
struct Node {
    vec3 lower{std::numeric_limits<float>::max()}, upper{-std::numeric_limits<float>::max()};
    uint32_t first{}, count{}, right{};
};
struct Ray {
    vec3 origin, direction, inverse;
    Ray(vec3 start, vec3 dir) : origin(start), direction(dir), inverse(1.f / dir) {}
};
struct Hit {
    float distance;
    vec3 normal{};
    glm::vec2 uv{};
    uint32_t packet{}, triangle{};
    bool front{};
};

class ReferenceScene {
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;

    uint32_t split(uint32_t first, uint32_t count) {
        const auto index = uint32_t(nodes.size());
        nodes.emplace_back();
        Node node;
        auto start = triangles.begin() + first;
        auto end = start + count;
        for (auto it = start; it != end; ++it) {
            node.lower = glm::min(node.lower, glm::min(it->a, glm::min(it->b, it->c)));
            node.upper = glm::max(node.upper, glm::max(it->a, glm::max(it->b, it->c)));
        }
        if (count <= 8) {
            node.first = first;
            node.count = count;
        } else {
            const auto size = node.upper - node.lower;
            int axis = size.x > size.y ? 0 : 1;
            if (size.z > size[axis]) axis = 2;
            const float pivot = 1.5f * (node.lower[axis] + node.upper[axis]);
            auto less = [=](const Triangle& t) { return t.a[axis] + t.b[axis] + t.c[axis] < pivot; };
            uint32_t left = uint32_t(std::partition(start, end, less) - start);
            if (left < count / 16 + 1 || count - left < count / 16 + 1) {
                left = count / 2;
                std::nth_element(start, start + left, end, [=](const Triangle& l, const Triangle& r) {
                    return l.a[axis] + l.b[axis] + l.c[axis] < r.a[axis] + r.b[axis] + r.c[axis];
                });
            }
            split(first, left);
            node.right = split(first + left, count - left);
        }
        nodes[index] = node;
        return index;
    }

    bool trace(uint32_t index, const Ray& ray, Hit& hit, bool anyHit, bool casters = false, float minimum = 1e-5f) const {
        const auto& node = nodes[index];
        const auto a = (node.lower - ray.origin) * ray.inverse;
        const auto b = (node.upper - ray.origin) * ray.inverse;
        const auto lo = glm::min(a, b), hi = glm::max(a, b);
        if (std::max({lo.x, lo.y, lo.z, 0.f}) > std::min({hi.x, hi.y, hi.z, hit.distance})) return false;
        if (node.count == 0) {
            bool left = trace(index + 1, ray, hit, anyHit, casters, minimum);
            if (left && anyHit) return true;
            return trace(node.right, ray, hit, anyHit, casters, minimum) || left;
        }
        bool found = false;
        for (uint32_t i = node.first; i < node.first + node.count; ++i) {
            const auto& t = triangles[i];
            if (casters && !t.casts) continue;
            const vec3 e = t.b - t.a, f = t.c - t.a;
            const vec3 h = glm::cross(ray.direction, f);
            const float det = glm::dot(e, h);
            if (std::abs(det) < 1e-10f) continue;
            const vec3 delta = ray.origin - t.a;
            const float u = glm::dot(delta, h) / det;
            if (u < 0 || u > 1) continue;
            const auto q = glm::cross(delta, e);
            const float v = glm::dot(ray.direction, q) / det;
            if (v < 0 || u + v > 1) continue;
            const float d = glm::dot(f, q) / det;
            if (d <= minimum || d >= hit.distance) continue;
            if (anyHit) return true;
            hit.distance = d;
            hit.uv = {u,v};
            hit.packet = t.packet;
            hit.triangle = t.triangle;
            hit.front = det > 0;
            hit.normal = glm::normalize(glm::cross(e, f)) * (det > 0 ? 1.f : -1.f);
            found = true;
        }
        return found;
    }

public:
    ReferenceScene() {
        Sponza source;
        std::vector<uint8_t>().swap(source.color);
        std::vector<uint8_t>().swap(source.surface);
        triangles.reserve(source.indices.size() / 3);
        auto draws = source.scene->draws();
        for (uint32_t packet = 0; packet < draws.size(); ++packet) {
            const auto& draw = draws[packet];
            if (draw.alphaBlend) continue;
            const auto& world = source.scene->records()[draw.instanceSlot].world;
            auto point = [&](uint32_t i) { return vec3(world * vec4(source.vertices[source.indices[i]].position, 1)); };
            for (uint32_t i = draw.mesh.firstIndex; i < draw.mesh.firstIndex + draw.mesh.indexCount; i += 3)
                triangles.push_back({point(i), point(i+1), point(i+2), packet, (i-draw.mesh.firstIndex)/3, draw.castShadow});
        }
        nodes.reserve(triangles.size() / 2);
        split(0, uint32_t(triangles.size()));
    }

    bool closest(const Ray& ray, Hit& hit, bool casters) const {
        return trace(0,ray,hit,false,casters,0.05f);
    }

    float visibility(const Ray& camera, float rotation) const {
        Hit surface{150};
        if (!trace(0, camera, surface, false)) return -1;
        const auto n = surface.normal;
        const auto axis = std::abs(n.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0);
        const auto t = glm::normalize(glm::cross(n, axis));
        const auto b = glm::cross(n, t);
        const auto origin = camera.origin + camera.direction * surface.distance + 0.0005f * n;
        constexpr int rays = 256;
        int visible = 0;
        for (int i = 0; i < rays; ++i) {
            const float r2 = (float(i) + 0.5f) / rays;
            const float phi = float(i) * 2.39996323f + rotation;
            const auto direction = std::sqrt(r2) * (t * std::cos(phi) + b * std::sin(phi)) + n * std::sqrt(1 - r2);
            Hit bound{cosmic::RendererOptions{}.ambientRadius};
            visible += !trace(0, {origin, direction}, bound, true);
        }
        return float(visible) / rays;
    }
};
} // namespace cosmic::test
