#include "Visibility.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace cosmic::visibility {

Mode select(DrawMode request, const Capabilities& caps) {
    if (request == DrawMode::Direct || !caps.compute || !caps.firstInstance ||
        !caps.multiDraw || !caps.maxDrawCount || !caps.maxDispatchX)
        return Mode::Direct;
    return caps.drawCount && request == DrawMode::Automatic ? Mode::Count : Mode::Fixed;
}

std::vector<Batch> batches(std::span<const Draw> draws, uint32_t maxDrawCount, bool packetIds) {
    if (!maxDrawCount || draws.size() > UINT32_MAX)
        throw std::invalid_argument("Invalid indirect draw limit or packet count");
    const auto limit = std::min(maxDrawCount, groupSize);
    std::vector<Batch> result;
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& d = draws[i];
        // Keep packet order intact. The visibility pass selects a
        // pipeline by coverage, then indexes the material in the shader.
        const bool compatible = i && d.alphaBlend == draws[i-1].alphaBlend && d.pane == draws[i-1].pane &&
            (packetIds && !d.alphaBlend ? d.masked == draws[i-1].masked : d.materialIndex == draws[i-1].materialIndex);
        if (!compatible || result.back().count == limit)
            result.push_back({i, 0, d.materialIndex, uint32_t(d.alphaBlend)});
        ++result.back().count;
    }
    return result;
}

glm::mat4 camera(const View& view, float aspect, bool reverseZ) {
    return CameraFrame(view.camera(),aspect,view.orthographicHeight).viewProjection(reverseZ);
}

Frustum extract(const glm::mat4& viewProjection) {
    // Vulkan clip inequalities: -w <= x,y <= w and 0 <= z <= w.
    const auto row = glm::transpose(viewProjection);
    Frustum planes{row[3] + row[0], row[3] - row[0], row[3] + row[1],
                   row[3] - row[1], row[2], row[3] - row[2]};
    for (auto& plane : planes) {
        const auto length = glm::length(glm::vec3(plane));
        if (!(length > 0) || !std::isfinite(length) || !std::isfinite(plane.w))
            throw std::invalid_argument("Invalid view frustum");
        plane /= length;
        plane.w += margin;
    }
    return planes;
}

// Test both ends. Leaving the view changes the previous light's pixels
// even if the new light cannot illuminate any of them. Pad the unjittered
// frustum for all subpixel samples, including reconstructed resolutions.
bool lightingChange(glm::mat4 projection, glm::vec2 texel, uint64_t changed,
                    std::span<const PointLight> previous, std::span<const PointLight> current) {
    if (!changed) return false;
    if (previous.size() != current.size() || size_t(std::bit_width(changed)) > current.size()) return true;
    for (int i = 0; i < 4; ++i) {
        auto& column = projection[i];
        column.x /= 1 + 2*texel.x;
        column.y /= 1 + 2*texel.y;
    }
    const auto planes = extract(projection);
    const auto touches = [&](const PointLight& light) {
        const glm::vec4 center(light.position,1);
        for (const auto& plane : planes)
            if (glm::dot(center,plane) < -light.range) return false;
        return true;
    };
    while (changed) {
        const auto i = std::countr_zero(changed);
        if (touches(previous[i]) || touches(current[i])) return true;
        changed &= changed-1;
    }
    return false;
}

bool visible(const Frustum& frustum, const glm::mat4& world, Bounds local) {
    std::array<glm::vec4, 8> corners;
    for (size_t i = 0; i < corners.size(); ++i)
        corners[i] = world * glm::vec4(i & 1 ? local.upper.x : local.lower.x,
                                      i & 2 ? local.upper.y : local.lower.y,
                                      i & 4 ? local.upper.z : local.lower.z, 1);
    for (const auto& plane : frustum) {
        if (std::ranges::all_of(corners, [&](auto p) { return glm::dot(plane, p) < 0.f; }))
            return false;
    }
    return true;
}

// Preserve packet order for GPU culling, acceleration structures and
// material lookup. Only the small late transparent list is camera ordered.
void orderPanes(std::vector<uint32_t>& order, std::span<const Draw> draws,
                const RenderScene& world, const glm::mat4& camera) {
    order.clear();
    const auto frustum = extract(camera);
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& d = draws[i];
        if (!d.pane || d.hidden) continue;
        if (visible(frustum,world.records()[d.instanceSlot].world,world.primitive(d.primitiveIndex).bounds))
            order.push_back(i);
    }
    const auto forward = glm::transpose(camera)[3];
    auto distance = [&](uint32_t i) {
        const auto& d = draws[i];
        const auto& bounds = world.primitive(d.primitiveIndex).bounds;
        auto center = glm::vec4((bounds.lower+bounds.upper)*0.5f,1);
        return glm::dot(forward, world.records()[d.instanceSlot].world*center);
    };
    std::ranges::sort(order,[&](uint32_t a, uint32_t b) {
        float x = distance(a), y = distance(b);
        return x == y ? a < b : x > y;
    });
}

} // namespace cosmic::visibility
