#include "Orrery.hpp"

#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <cmath>

using namespace glm;
using cosmic::MeshRange;

namespace {
const vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};

// The studio shader uses the fourth channel for roughness, or a special surface mode.
const vec4 brass{0.95f, 0.46f, 0.135f, 0.24f};
const vec4 gold{1.0f, 0.70f, 0.32f, 0.16f};
const vec4 titanium{0.19f, 0.26f, 0.34f, 0.32f};
const vec4 black{0.026f, 0.045f, 0.075f, 0.37f};
const vec4 cyan{0.04f, 3.8f, 5.2f, -1};
const vec4 amber{5.8f, 2.4f, 0.46f, -1};
}

void Orrery::add(MeshRange mesh, vec4 material, int joint, vec3 offset, float scale) {
    parts.push_back({mesh, material, joint, offset, scale});
}

MeshRange Orrery::sphere(int rings, int slices) {
    const auto first = uint32_t(indices.size());
    const auto base = uint32_t(vertices.size());
    for (int i = 0; i <= rings; ++i) {
        const float phi = pi<float>() * i / rings;
        for (int j = 0; j <= slices; ++j) {
            const float a = two_pi<float>() * j / slices;
            const vec3 p{std::sin(phi) * std::cos(a), std::cos(phi), std::sin(phi) * std::sin(a)};
            vertices.push_back({p, p});
            if (i && j) {
                const auto k = base + i * (slices + 1) + j;
                const auto prev = k - (slices + 1);
                indices.insert(indices.end(), {prev - 1, prev, k, k, k - 1, prev - 1});
            }
        }
    }
    return {first, uint32_t(indices.size()) - first};
}

// Sweep a chamfered rectangle around the Z axis. Interrupted sweeps form engraved scales.
MeshRange Orrery::band(float radius, float width, float thickness, int ticks, float coverage) {
    const auto first = uint32_t(indices.size());
    const float w = width / 2, h = thickness / 2, b = 0.36f * std::min(w, h);
    const std::array<vec2, 8> profile{{
        {w-b,h}, {-w+b,h}, {-w,h-b}, {-w,-h+b},
        {-w+b,-h}, {w-b,-h}, {w,-h+b}, {w,h-b}
    }};
    const int steps = std::max(1, int(192 * coverage / ticks));
    for (int tick = 0; tick < ticks; ++tick) {
        for (size_t side = 0; side < profile.size(); ++side) {
            const auto p = profile[side], q = profile[(side + 1) % profile.size()];
            const vec2 n = normalize(vec2(q.y - p.y, p.x - q.x));
            for (int i = 0; i <= steps; ++i) {
                const float a = two_pi<float>() * (tick + coverage * (float(i) / steps - 0.5f)) / ticks;
                const vec3 radial{std::cos(a), std::sin(a), 0};
                const auto k = uint32_t(vertices.size());
                for (auto v : {p, q})
                    vertices.push_back({radial * (radius + v.x) + Z * v.y, radial * n.x + Z * n.y});
                if (i)
                    indices.insert(indices.end(), {k-2, k, k+1, k+1, k-1, k-2});
            }
        }
        if (coverage < 1.f) {
            for (float sign : {-1.f, 1.f}) {
                const float a = two_pi<float>() * (tick + sign * coverage * 0.5f) / ticks;
                const vec3 radial{std::cos(a), std::sin(a), 0};
                const vec3 normal = sign * cross(Z, radial);
                const auto k = uint32_t(vertices.size());
                for (auto v : profile)
                    vertices.push_back({radial * (radius + v.x) + Z * v.y, normal});
                for (uint32_t j = 2; j < profile.size(); ++j)
                    indices.insert(indices.end(), {k, k + j - 1, k + j});
            }
        }
    }
    return {first, uint32_t(indices.size()) - first};
}

Orrery::Orrery() {
    const auto ball = sphere(32, 64);
    add(ball, {0, 0, 0, 2}, 0, {}, 80); // distant sky
    const auto first = uint32_t(indices.size());
    const auto k = uint32_t(vertices.size());
    for (auto p : {X+Z, X-Z, -X-Z, -X+Z})
        vertices.push_back({p * 55.f, Y});
    indices.insert(indices.end(), {k, k+1, k+2, k, k+2, k+3});
    add({first, 6}, {0, 0, 0, 3}, 0, -1.73f * Y);

    // Low instrument plinth.
    add(band(0.69f, 1.38f, 0.12f), black, 1);
    add(band(1.37f, 0.05f, 0.08f), brass, 1);
    add(band(1.32f, 0.006f, 0.006f), cyan, 1, 0.06f * Z);
    add(band(1.24f, 0.07f, 0.008f, 144, 0.15f), gold, 1, 0.059f * Z);
    add(band(1.12f, 0.015f, 0.01f), brass, 1, 0.06f * Z);
    add(band(0.67f, 0.095f, 0.09f), titanium, 1, 0.065f * Z);
    add(band(0.59f, 0.016f, 0.014f), cyan, 1, 0.065f * Z);
    add(band(0.38f, 0.005f, 0.012f), cyan, 1, 0.065f * Z);

    // Three independently turning, nested gimbals.
    for (int i = 0; i < 3; ++i) {
        const float r = 1.44f - i * 0.267f;
        const int joint = i + 2;
        const auto body = band(r, 0.105f, 0.136f);
        const auto lip = band(r + 0.042f, 0.025f, 0.024f);
        const auto rim = band(r - 0.046f, 0.019f, 0.021f);
        const auto scale = band(r, 0.031f, 0.005f, 120 - 24 * i, 0.115f);
        const auto marks = band(r, 0.054f, 0.006f, 24, 0.057f);
        add(body, i == 1 ? brass : titanium, joint);
        for (float sign : {-1.f, 1.f}) {
            add(lip, gold, joint, sign * 0.065f * Z);
            add(rim, brass, joint, sign * 0.065f * Z);
            add(scale, i == 1 ? black : gold, joint, sign * 0.068f * Z);
            add(marks, i == 1 ? amber : cyan, joint, sign * 0.071f * Z);
        }
        add(band(r + 0.051f, 0.01f, 0.052f), black, joint);
        add(band(r + 0.057f, 0.006f, 0.012f, 12, 0.82f), i == 1 ? amber : cyan, joint);
        add(band(r - 0.053f, 0.006f, 0.009f), cyan, joint);
        add(band(r + 0.103f, 0.009f, 0.009f), gold, joint);
        for (float sign : {-1.f, 1.f}) {
            const vec3 p = sign * (r + 0.103f) * X;
            add(ball, brass, joint, p, 0.093f);
            add(ball, black, joint, p + 0.052f * Z, 0.059f);
            add(ball, cyan, joint, p + 0.097f * Z, 0.024f);
        }
    }
    add(sphere(80, 144), {0, 0, 0, 4}, 5, {}, 0.59f);
    add(band(0.683f, 0.018f, 0.016f), gold, 5);
    add(band(0.712f, 0.006f, 0.006f), cyan, 5);
    add(ball, gold, 5, -0.712f * X, 0.064f);
}

std::vector<cosmic::Draw> Orrery::pose(float time) const {
    const std::array<quat, 6> orientation{
        quat(1, 0, 0, 0), angleAxis(-half_pi<float>(), X),
        angleAxis(-0.49f + 0.22f * std::sin(time * 0.53f), Y) * angleAxis(0.21f, X) * angleAxis(0.52f + time * 0.14f, Z),
        angleAxis(-0.48f, Z) * angleAxis(1.02f + time * 0.36f, Y) * angleAxis(0.4f + time * 0.16f, Z),
        angleAxis(0.31f + 0.19f * time, Z) * angleAxis(-1.07f - time * 0.49f, X) * angleAxis(time * 0.26f, Z),
        angleAxis(-0.39f, Z) * angleAxis(1.08f + 0.28f * std::sin(time), X) * angleAxis(-time * 0.65f, Z)
    };
    std::vector<cosmic::Draw> draws;
    draws.reserve(parts.size());
    for (auto& part : parts) {
        const auto& q = orientation[part.joint];
        const float height = part.joint == 1 ? -1.67f : (part.joint > 1 ? 0.024f * std::sin(time * 1.4f) : 0);
        draws.push_back({part.mesh, q, q * part.offset + height * Y, part.scale, part.material});
    }
    return draws;
}
