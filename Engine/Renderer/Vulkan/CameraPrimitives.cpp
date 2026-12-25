#include "CameraPrimitives.hpp"
#include <Renderer/Deformation.hpp>
#include <Renderer/RenderScene.hpp>
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace cosmic::vk {
namespace {
struct Element {
    glm::vec3 lower, upper;
    uint32_t packet, element;
};

glm::uvec4 bounds(glm::vec3 v, uint32_t info) {
    return {std::bit_cast<uint32_t>(v.x), std::bit_cast<uint32_t>(v.y), std::bit_cast<uint32_t>(v.z), info};
}

// Preorder layout with forward escape links, so traversal needs no
// shader stack. Each leaf holds at most eight (packet, element) pairs.
void branch(std::vector<glm::uvec4>& rows, std::span<Element> elements, size_t limit) {
    auto lo=elements.front().lower, hi=elements.front().upper;
    for (const auto& e:elements.subspan(1)) {
        lo=glm::min(lo,e.lower);
        hi=glm::max(hi,e.upper);
    }
    const auto offset=rows.size();
    const auto n=elements.size();
    if (offset+2+(n+1)/2>limit) throw std::length_error("Camera primitives exceed storage buffer range");
    rows.resize(offset+2);
    if (n>8) {
        const auto size=hi-lo;
        const int axis=size.z>std::max(size.x,size.y) ? 2 : size.y>size.x ? 1 : 0;
        std::ranges::nth_element(elements,elements.begin()+n/2,{},[axis](const Element& e) {
            return e.lower[axis]*.5f+e.upper[axis]*.5f;
        });
        branch(rows,elements.first(n/2),limit);
        branch(rows,elements.subspan(n/2),limit);
    } else {
        for (size_t i=0;i<n;i+=2) {
            const auto& a=elements[i];
            const auto& b=elements[std::min(n-1,i+1)];
            rows.emplace_back(a.packet,a.element,b.packet,b.element);
        }
    }
    rows[offset]=bounds(lo,uint32_t(rows.size()));
    rows[offset+1]=bounds(hi,n>8 ? 0u : uint32_t(n));
}
} // namespace

void CameraPrimitives::init(const Geometry& geometry) {
    for (uint32_t i=0;i<geometry.rayPrimitives.size();++i) {
        const auto& primitive=geometry.rayPrimitives[i];
        if (primitive.topology==MeshTopology::Triangles) continue;
        const auto [first,count]=primitive.range;
        if (!validElements(primitive.topology,count) || first>geometry.indices.size() ||
            count>geometry.indices.size()-first) throw std::invalid_argument("Invalid camera primitive range");
        auto& stream=streams[i];
        const auto* part=geometry.deformation ? geometry.deformation->section(i) : nullptr;
        if (part) stream.posed.reserve(count);
        else stream.positions.reserve(count);
        for (auto v:geometry.indices.subspan(first,count)) {
            if (part) {
                if (v<part->firstVertex || v-part->firstVertex>=part->vertexCount)
                    throw std::invalid_argument("Invalid deformed camera primitive");
                stream.posed.push_back(v-part->firstVertex);
            } else {
                if (v>=geometry.vertices.size()) throw std::invalid_argument("Invalid camera vertex");
                stream.positions.push_back(geometry.vertices[v].position);
            }
        }
    }
}

std::vector<glm::uvec4> CameraPrimitives::build(const RenderScene& scene, std::span<const Draw> draws,
                                               size_t limit) const {
    size_t count{};
    for (const auto& draw:draws)
        if (!draw.hidden && !draw.surface()) count+=draw.mesh.indexCount/elementWidth(draw.topology);
    if ((count+1)/2>limit) throw std::length_error("Camera primitives exceed storage buffer range");
    std::vector<Element> elements;
    elements.reserve(count);
    for (uint32_t packet=0;packet<draws.size();++packet) {
        const auto& draw=draws[packet];
        if (draw.hidden || draw.surface()) continue;
        const auto& stream=streams.at(draw.primitiveIndex);
        const auto& world=scene.records()[draw.instanceSlot].world;
        const auto pose=stream.posed.empty() ? std::span<const Vertex>{} : scene.posedSection(draw.primitiveIndex);
        const auto width=elementWidth(draw.topology);
        if (stream.positions.size()+stream.posed.size()!=draw.mesh.indexCount)
            throw std::invalid_argument("Camera primitive count changed without replacing geometry");
        auto position=[&](uint32_t i) {
            const auto v=stream.posed.empty() ? stream.positions[i] : pose[stream.posed[i]].position;
            return glm::vec3(world*glm::vec4(v,1.f));
        };
        for (uint32_t i=0;i<draw.mesh.indexCount;i+=width) {
            const auto a=position(i),b=width==1 ? a : position(i+1);
            elements.push_back({glm::min(a,b),glm::max(a,b),packet,i/width});
        }
    }
    std::vector<glm::uvec4> rows;
    if (!elements.empty()) {
        rows.reserve(std::min(count,limit));
        branch(rows,elements,limit);
    }
    return rows;
}

} // namespace cosmic::vk
