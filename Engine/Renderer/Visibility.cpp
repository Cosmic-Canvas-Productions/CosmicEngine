#include "Visibility.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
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
        const bool compatible = i && d.topology==draws[i-1].topology && d.alphaBlend == draws[i-1].alphaBlend && d.ordered() == draws[i-1].ordered() &&
            (packetIds && !d.alphaBlend ? d.masked == draws[i-1].masked : d.materialIndex == draws[i-1].materialIndex);
        if (!compatible || result.back().count == limit)
            result.push_back({i, 0, d.materialIndex, uint32_t(d.alphaBlend)});
        ++result.back().count;
    }
    return result;
}

glm::mat4 camera(const View& view, float aspect, bool reverseZ) {
    return CameraFrame(view.camera(),view.cameraAspect(aspect)).viewProjection(reverseZ);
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
        if (light.directional || light.range==0) return true;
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

// Pack an outward-rounded rectangle in normalized display coordinates.
// Project each endpoint before combining them. An off-screen move or a
// teleport past the camera need not invalidate the entire viewport.
uint32_t overlayRegion(const glm::mat4& current, const glm::mat4& previous,
                       std::span<const Bounds> changes, glm::vec2 texel) {
    constexpr uint32_t full = 0xffff0000u;
    glm::vec2 lower(1), upper(0);
    // Draw scheduling only asks for the current projection. Resolve
    // invalidation supplies both endpoints of a camera move.
    const std::array views{&current,&previous};
    const auto cameras=std::span(views).first(&current == &previous ? 1u : 2u);
    for (const auto& box : changes) for (const auto* camera : cameras) {
        glm::vec2 lo(std::numeric_limits<float>::max()), hi(-lo);
        unsigned behind = 0;
        for (unsigned i=0; i<8; ++i) {
            const auto clip = *camera * glm::vec4(i & 1 ? box.upper.x : box.lower.x,
                                                  i & 2 ? box.upper.y : box.lower.y,
                                                  i & 4 ? box.upper.z : box.lower.z, 1);
            if (clip.w <= 0) {
                ++behind;
                continue;
            }
            const auto uv = glm::vec2(clip)*(.5f/clip.w)+.5f;
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return full;
            lo = glm::min(lo,uv);
            hi = glm::max(hi,uv);
        }
        if (behind == 8) continue;
        if (behind) return full;
        // Allow for subpixel jitter and the reconstruction footprint.
        lo -= 3.f*texel;
        hi += 3.f*texel;
        if (glm::any(glm::greaterThan(lo,glm::vec2(1))) || glm::any(glm::lessThan(hi,glm::vec2(0)))) continue;
        lower = glm::min(lower,lo);
        upper = glm::max(upper,hi);
    }
    if (lower.x > upper.x) return 0;
    const auto lo = glm::uvec2(glm::floor(glm::clamp(lower,0.f,1.f)*255.f));
    const auto hi = glm::uvec2(glm::ceil(glm::clamp(upper,0.f,1.f)*255.f));
    return lo.x | (lo.y<<8) | (hi.x<<16) | (hi.y<<24);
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
        if (!d.ordered() || d.hidden) continue;
        if (visible(frustum,world.records()[d.instanceSlot].world,world.primitive(d.primitiveIndex).bounds))
            order.push_back(i);
    }
    const auto rows=glm::transpose(camera);
    auto forward=glm::dvec4(rows[3]);
    if (glm::dvec3(forward)==glm::dvec3(0)) {
        // Parallel projection has constant clip W. The cross product of
        // the Vulkan image axes points into the scene for either depth order.
        const auto axis=glm::cross(glm::dvec3(rows[0]),glm::dvec3(rows[1]));
        forward=glm::dvec4(glm::normalize(axis),0);
    }
    auto distance = [&](uint32_t i) {
        const auto& d = draws[i];
        const auto& bounds = world.primitive(d.primitiveIndex).bounds;
        // A part can be far from its model origin in authored units.
        // Compute through the unit conversion before narrowing so that
        // adding finite corners cannot produce NaNs in the sort key.
        const auto center = (glm::dvec3(bounds.lower)+glm::dvec3(bounds.upper))*.5;
        const auto transform = glm::dmat4(world.records()[d.instanceSlot].world);
        return glm::dot(forward, transform*glm::dvec4(center,1));
    };
    std::ranges::sort(order,[&](uint32_t a, uint32_t b) {
        const auto x = distance(a), y = distance(b);
        return x == y ? a < b : x > y;
    });
}

} // namespace cosmic::visibility
