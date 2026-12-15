#include "GardenDetail.hpp"

#include <algorithm>
#include <stdexcept>

namespace sponza {
namespace garden {
using cosmic::SkinWeights;

SkinWeights Flex::at(float t) const {
    if (base == tip || t <= 0.25f) return SkinWeights::rigid(base);
    if (t >= 0.75f) return SkinWeights::rigid(tip);
    const float w = 2*t-0.5f;
    return SkinWeights::blend({base,tip,0,0},{1-w,w,0,0});
}

uint32_t Plant::joint(Growth kind, SkinWeights parent, vec3 origin, vec3 axis,
                      float compliance, vec3 normal) {
    if (joints.empty()) return 0;
    if (joints.size() >= 65536) throw std::length_error("Too many plant joints");
    joints.push_back({kind,parent,origin,unit(axis,up),normal,compliance});
    return uint32_t(joints.size()-1);
}

Flex Plant::segment(Growth kind, SkinWeights parent, vec3 root, vec3 center, vec3 axis,
                    float compliance, vec3 normal) {
    const auto base = joint(kind,parent,root,axis,0.42f*compliance,normal);
    const auto tip = joint(kind,SkinWeights::rigid(base),center,axis,0.58f*compliance,normal);
    return {base,tip};
}

void Part::attach(size_t first, SkinWeights binding) {
    // Default-constructed entries anchor intervening static geometry.
    weights.resize(first);
    weights.resize(vertices.size(),binding);
}

void Part::attach(size_t first, Flex segment, uint32_t columns) {
    if (!segment.base) return;
    weights.resize(first);
    const size_t count = (vertices.size()-first)/columns;
    for (size_t j = 0; j < count; ++j)
        weights.insert(weights.end(),columns,segment.at(float(j)/float(count-1)));
}

void Plant::blade(SkinWeights parent, vec3 root, vec3 axis, vec3 facing,
                  float width, float bend, float twist, uint32_t tile, bool ivy) {
    const auto first = foliage.vertices.size();
    foliage.blade(root,axis,facing,width,bend,twist,tile,ivy);
    if (joints.empty()) return;
    auto d = unit(axis,up);
    auto normal = unit(facing-d*glm::dot(facing,d),up);
    const auto flex = segment(Growth::Leaf,parent,root,root+axis*0.42f+normal*(0.18f*bend),
                              axis,std::clamp(0.5f+6.f*width,0.6f,1.4f),normal);
    foliage.attach(first,flex,ivy ? 7 : 5);
}

void Plant::bind(PlantBindings& animation, const cosmic::MeshAsset& mesh, glm::mat4 world) const {
    animation.rigs.push_back({mesh.firstPrimitive,world,joints});
    for (const Part* part : {&solid,&foliage}) {
        // Pointed tips and lathe poles can have an unreferenced end vertex.
        const auto [low,high] = std::ranges::minmax(part->indices);
        auto& copy = animation.influences.emplace_back();
        copy.resize(high-low+1);
        for (size_t i = low; i <= high && i < part->weights.size(); ++i)
            copy[i-low] = part->weights[i];
    }
}
} // namespace garden

void PlantBindings::append(std::vector<uint32_t>& parts, std::vector<cosmic::SkinBinding>& skins) const {
    for (size_t i = 0; i < rigs.size(); ++i) {
        const auto& rig = rigs[i];
        for (uint32_t j = 0; j < 2; ++j) {
            parts.push_back(rig.firstPrimitive+j);
            skins.push_back({parts.back(),uint32_t(rig.joints.size()),influences.at(2*i+j)});
        }
    }
}
} // namespace sponza
