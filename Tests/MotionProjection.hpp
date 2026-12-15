#pragma once

#include "LinearCapture.hpp"
#include <Renderer/RenderScene.hpp>
#include <Renderer/Visibility.hpp>
#include <algorithm>
#include <span>

namespace deformation {
struct Surface {
    uint32_t primitive;
    glm::mat4 world;
};

struct Projection {
    int samples, outliers;
    double mean;
};

// Independent software projection. Match a visible raster sample on the
// moving surface, then carry its perspective-correct barycentrics into the
// earlier triangle and compare the actual UV displacement.
inline Projection flow(int w, int h, const cosmic::View& v, std::span<const Surface> surfaces,
                       const cosmic::RenderScene& scene, std::span<const cosmic::Vertex> prior,
                       const LinearCapture& depth, const LinearCapture& velocity) {
    using glm::vec2;
    using glm::vec3;
    using glm::vec4;
    const auto camera = cosmic::visibility::camera(v,float(w)/float(h),true);
    const auto& layout = *scene.deformation();
    const auto live = scene.posedVertices();
    const vec2 size(w,h);
    double sum = 0;
    int count = 0, large = 0;
    auto edge = [](vec2 a,vec2 b) { return a.x*b.y-a.y*b.x; };
    for (const auto& p : surfaces) {
        auto& stream = layout.section(p.primitive)->indices;
        const auto clip = camera*p.world;
        for (size_t k = 0; k < stream.size(); k += 3) {
            vec2 screen[3]{};
            vec4 old[3]{};
            vec3 inv{};
            bool clipped = false;
            for (int j = 0; j < 3; ++j) {
                const auto index = stream[k+j]-layout.firstVertex();
                const auto point = clip*vec4(live[index].position,1);
                if (point.w <= 0.05f) { clipped = true; break; }
                inv[j] = 1.f/point.w;
                screen[j] = (vec2(point)*inv[j]+1.f)*size*0.5f-0.5f;
                old[j] = clip*vec4(prior[index].position,1);
            }
            if (clipped) continue;
            const auto lo = glm::ivec2(glm::ceil(glm::min(screen[0],glm::min(screen[1],screen[2]))));
            const auto hi = glm::ivec2(glm::floor(glm::max(screen[0],glm::max(screen[1],screen[2]))));
            const auto ab = screen[1]-screen[0], ac = screen[2]-screen[0];
            const float area = edge(ab,ac);
            if (std::abs(area) < 1e-6f) continue;
            for (int y = std::max(lo.y,0); y <= std::min(h-1,hi.y); ++y) {
                for (int x = std::max(lo.x,0); x <= std::min(w-1,hi.x); ++x) {
                    const auto delta = vec2(x,y)-screen[0];
                    const float u = edge(delta,ac)/area, r = edge(ab,delta)/area;
                    if (u < 0.04f || r < 0.04f || u+r > 0.96f) continue;
                    const auto b = vec3(1-u-r,u,r)*inv;
                    const float z = 1.f/(b.x+b.y+b.z);
                    if (std::abs(depth.rgb[y*w+x].r - std::log2(1.f+z)/std::log2(151.f)) > 0.00025f) continue;
                    const auto before = old[0]*b.x+old[1]*b.y+old[2]*b.z;
                    const auto motion = 0.5f*(vec2(before)/before.w+1.f) - (vec2(x,y)+0.5f)/size;
                    if (glm::length(motion)*h < 0.25f) continue;
                    const auto expected = glm::clamp(0.5f+8.f*motion,vec2(0),vec2(1));
                    const float error = glm::length((expected-vec2(velocity.rgb[y*w+x]))*size/8.f);
                    sum += error;
                    ++count;
                    large += error > 0.1f;
                }
            }
        }
    }
    return {count,large,sum/std::max(count,1)};
}
} // namespace deformation
