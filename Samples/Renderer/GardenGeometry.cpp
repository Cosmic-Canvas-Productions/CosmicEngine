#include "GardenDetail.hpp"

#include <algorithm>
#include <stdexcept>

namespace sponza::garden {
uint32_t Part::vertex(vec3 p, vec3 n, uint32_t tile, vec2 uv) {
    // Bleed a ring of the material into each gutter before mip generation.
    vec2 origin{float(tile%4),float(tile/4)};
    vec2 at = (origin+0.035f+uv*0.93f)*0.25f;
    vertices.push_back({p,unit(n,up),at});
    return uint32_t(vertices.size()-1);
}

void Part::triangle(uint32_t a, uint32_t b, uint32_t c) {
    const auto& x = vertices[a];
    const auto& y = vertices[b];
    const auto& z = vertices[c];
    const auto plane = glm::cross(y.position-x.position,z.position-x.position);
    if (glm::dot(plane,plane) < 1e-22f) return;
    if (glm::dot(plane,x.normal+y.normal+z.normal) < 0) std::swap(b,c);
    indices.insert(indices.end(),{a,b,c});
}

void Part::stitch(uint32_t first, uint32_t width, uint32_t rows) {
    for (uint32_t y = 0; y + 1 < rows; ++y) {
        for (uint32_t x = 0; x + 1 < width; ++x) {
            uint32_t a = first + y*width + x;
            triangle(a,a+width,a+1);
            triangle(a+1,a+width,a+width+1);
        }
    }
}

void Part::branch(std::span<const vec4> path, uint32_t sides, Finish tile) {
    const auto first = uint32_t(vertices.size());
    vec3 side{};
    for (size_t j = 0; j < path.size(); ++j) {
        const auto& before = path[j ? j-1 : 0];
        const auto& after = path[std::min(j+1,path.size()-1)];
        const vec3 delta = vec3(after-before);
        const auto axis = unit(delta,up);
        const auto taper = (before.w-after.w)/std::max(0.00001f,glm::length(delta));
        // Parallel transport keeps the grain along a bent branch.
        if (j == 0) side = std::abs(axis.y) > 0.9f ? vec3(1,0,0) : up;
        side = unit(side-axis*glm::dot(side,axis),vec3(1,0,0));
        const auto across = glm::cross(axis,side);
        for (uint32_t i = 0; i <= sides; ++i) {
            const float u = float(i)/float(sides), t = float(j)/float(path.size()-1);
            const float theta = i == sides ? 0 : tau*u;
            const auto normal = side*std::cos(theta) + across*std::sin(theta);
            const float knots = tile == Bark ? 1 + 0.08f*std::sin(theta*5 + t*7) : 1;
            vertex(vec3(path[j])+path[j].w*knots*normal,normal+taper*axis,tile,{u,t});
        }
    }
    stitch(first,sides+1,uint32_t(path.size()));
}

void Part::ceramic(std::span<const vec2> profile, Finish tile, float relief) {
    constexpr uint32_t sides = 96;
    const auto first = uint32_t(vertices.size());
    for (size_t j = 0; j < profile.size(); ++j) {
        const auto p = profile[j];
        const auto slope = profile[std::min(j+1,profile.size()-1)] - profile[j ? j-1 : 0];
        const float t = float(j)/float(profile.size()-1);
        const float fluting = relief*std::sin(pi*t);
        for (uint32_t i = 0; i <= sides; ++i) {
            const float u = float(i)/float(sides);
            const float a = i == sides ? 0 : u*tau;
            const auto out = horizontal(a);
            const float r = p.x + fluting*std::cos(24*a);
            const float tangent = 24*fluting*std::sin(24*a)/std::max(0.001f,p.x);
            const vec3 n = (out+tangent*horizontal(a+pi/2))*slope.y-slope.x*up;
            vertex(up*p.y+out*r,n,tile,{u,t});
        }
    }
    stitch(first,sides+1,uint32_t(profile.size()));
}

void Part::round(vec3 center, vec3 radii, Finish tile, uint32_t sides) {
    const auto first = uint32_t(vertices.size());
    const uint32_t rows = sides/2+1;
    for (uint32_t j = 0; j < rows; ++j) {
        float v = float(j)/float(rows-1);
        float angle = pi*(v-0.5f);
        for (uint32_t i = 0; i <= sides; ++i) {
            float u = float(i)/float(sides);
            vec3 normal = j == 0 ? -up : j+1 == rows ? up :
                          up*std::sin(angle)+horizontal(i == sides ? 0 : tau*u)*std::cos(angle);
            vertex(center+radii*normal,normal/radii,tile,{u,v});
        }
    }
    stitch(first,sides+1,rows);
}

// Construct folded, twisted blades with a slim midrib and real pointed tips.
// A curved section across the center vein breaks the highlight into two sides.
void Part::blade(vec3 root, vec3 axis, vec3 facing, float width, float bend,
                 float twist, uint32_t tile, bool ivy) {
    const auto first = uint32_t(vertices.size());
    const auto d = unit(axis,up);
    const auto x = unit(glm::cross(facing,d),unit(glm::cross(d,up),vec3(1,0,0)));
    const auto n = unit(glm::cross(d,x),up);
    const uint32_t rows = ivy ? 9 : 7;
    const uint32_t columns = ivy ? 7 : 5;
    constexpr float ivyWidths[]{0.04f,0.73f,1.f,0.68f,0.89f,0.49f,0.34f,0.18f,0.f};
    auto point = [&](float u, float t, float w) {
        const float angle = twist*(t-0.35f);
        const vec3 side = x*std::cos(angle)+n*std::sin(angle);
        const vec3 normal = n*std::cos(angle)-x*std::sin(angle);
        const float lobes = ivy ? std::abs(u)*std::sin(pi*t)*std::cos(t*3*pi)*0.10f : 0;
        const float rib = (0.18f*std::abs(u)-0.07f*u*u)*width*w;
        return root + axis*(t-lobes) + side*(u*w*width*0.5f) + normal*(rib+bend*t*t);
    };
    for (uint32_t j = 0; j < rows; ++j) {
        const float t = float(j)/float(rows-1);
        float w = ivy ? ivyWidths[j] : (j == 0 ? 0.07f : j+1 == rows ? 0.f :
                          std::pow(std::sin(pi*t),0.72f)*(1.13f-0.3f*t));
        for (uint32_t i = 0; i < columns; ++i) {
            const float u = 2*float(i)/float(columns-1)-1;
            const float h = std::max(w,0.07f);
            const vec3 du = point(u+0.03f,t,h)-point(u-0.03f,t,h);
            const vec3 dv = point(u,t+0.02f,h)-point(u,t-0.02f,h);
            const vec3 normal = unit(glm::cross(dv,du),n);
            vertex(point(u,t,w),normal,tile,{u*0.5f+0.5f,t});
        }
    }
    stitch(first,columns,rows);
}

cosmic::Bounds Part::append(DecorationScene& scene, uint32_t slot) const {
    if (indices.empty() || indices.size()%3) throw std::logic_error("Invalid garden primitive");
    const auto start = uint32_t(scene.indices.size());
    const auto base = uint32_t(scene.vertices.size());
    cosmic::Bounds bounds{vec3(1e30f),vec3(-1e30f)};
    for (const auto& v : vertices) {
        bounds.lower = glm::min(bounds.lower,v.position);
        bounds.upper = glm::max(bounds.upper,v.position);
    }
    scene.vertices.insert(scene.vertices.end(),vertices.begin(),vertices.end());
    for (uint32_t i : indices) scene.indices.push_back(base+i);
    scene.primitives.push_back({{start,uint32_t(indices.size())},bounds,slot});
    return bounds;
}

uint32_t Plant::append(DecorationScene& scene) const {
    const auto id = uint32_t(scene.meshes.size());
    const auto a = solid.append(scene,0);
    const auto b = foliage.append(scene,1);
    scene.meshes.push_back({{glm::min(a.lower,b.lower),glm::max(a.upper,b.upper)},id,
                            uint32_t(scene.primitives.size()-2),2,1});
    return id;
}
} // namespace sponza::garden
