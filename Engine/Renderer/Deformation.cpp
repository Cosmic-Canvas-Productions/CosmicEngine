#include "Deformation.hpp"

#include <Assets/Material.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic {
namespace {
bool same(MeshRange a, MeshRange b) {
    return a.firstIndex == b.firstIndex && a.indexCount == b.indexCount;
}

bool inside(glm::vec3 p, Bounds box) {
    return glm::all(glm::greaterThanEqual(p,box.lower)) && glm::all(glm::lessThanEqual(p,box.upper));
}
} // namespace

void MorphAttributes::validate(size_t vertices) const {
    if (!vertices || (!colors.empty() && colors.size()!=vertices) ||
        (!tangents.empty() && tangents.size()!=vertices) || additionalUV.size()%vertices ||
        additionalUV.size()/vertices>maxVertexTextureCoordinates-2)
        throw std::invalid_argument("Invalid morph attribute lengths");
    for (auto color:colors)
        if (!glm::all(glm::greaterThanEqual(color,glm::vec4(0))) ||
            !glm::all(glm::lessThanEqual(color,glm::vec4(1))))
            throw std::invalid_argument("Invalid morph color");
    for (auto tangent:tangents)
        if (tangent!=glm::vec4(0) && (!std::isfinite(glm::dot(tangent,tangent)) || std::abs(tangent.w)!=1))
            throw std::invalid_argument("Invalid morph tangent");
    for (auto uv:additionalUV)
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
            throw std::invalid_argument("Invalid morph texture coordinates");
}

MorphAttributes DeformationLayout::MorphRange::read(const Attributes& source,uint32_t count) const {
    MorphAttributes result;
    if (firstTangent!=UINT32_MAX) result.tangents=std::span(source.tangents).subspan(firstTangent,count);
    if (firstColor!=UINT32_MAX) result.colors=std::span(source.colors).subspan(firstColor,count);
    if (stride) result.additionalUV=std::span(source.additionalUV).subspan(firstUV,size_t(count)*stride);
    return result;
}

void DeformationLayout::MorphRange::write(Attributes& target,MorphAttributes data) const noexcept {
    if (firstTangent!=UINT32_MAX) std::ranges::copy(data.tangents,target.tangents.begin()+firstTangent);
    if (firstColor!=UINT32_MAX) std::ranges::copy(data.colors,target.colors.begin()+firstColor);
    if (stride) std::ranges::copy(data.additionalUV,target.additionalUV.begin()+firstUV);
}

DeformationLayout::DeformationLayout(std::span<const Vertex> source, std::span<const uint32_t> stream,
                                     std::span<const MeshPrimitive> primitives, std::span<const uint32_t> selected,
                                     std::span<const SkinBinding> skinning, std::span<const MorphBinding> morphs)
    : vertices(source.size()), indices(stream.size()) {
    if (vertices > UINT32_MAX || indices > UINT32_MAX || primitives.size() > UINT32_MAX ||
        selected.empty() || selected.size() > primitives.size())
        throw std::invalid_argument("Invalid deformable primitive selection");
    ranges.reserve(primitives.size());
    parts.reserve(selected.size());
    for (const auto& primitive : primitives) {
        const auto r = primitive.range;
        if (!validElements(primitive.topology,r.indexCount) || r.firstIndex > indices || r.indexCount > indices-r.firstIndex)
            throw std::invalid_argument("Invalid deformation index range");
        ranges.push_back(r);
    }
    uint32_t end = 0;
    first = UINT32_MAX;
    for (const auto p : selected) {
        if (p >= primitives.size()) throw std::invalid_argument("Missing deformable primitive");
        const auto r = ranges[p];
        const auto face = stream.subspan(r.firstIndex,r.indexCount);
        const auto [low,high] = std::ranges::minmax(face);
        if (high >= vertices) throw std::invalid_argument("Invalid deformation vertex");
        first = std::min(low,first);
        end = std::max(high+1,end);
        auto bounds = primitives[p].bounds;
        for (auto index : face) {
            const auto& v = source[index];
            const float length = glm::dot(v.normal,v.normal);
            if (!inside(v.position,bounds) || !(length > 1e-12f) || !std::isfinite(length))
                throw std::invalid_argument("Invalid bind pose or primitive bounds");
        }
        parts.push_back({p,low,high-low+1,r,bounds,{face.begin(),face.end()},{},{},primitives[p].topology});
    }
    std::ranges::sort(parts,{},&Section::primitive);
    reference.assign(source.begin()+first,source.begin()+end);
    validate(source,stream);
    for (const auto& input : skinning) {
        const auto part = std::ranges::lower_bound(parts,input.primitive,{},&Section::primitive);
        if (part == parts.end() || part->primitive != input.primitive || part->skin)
            throw std::invalid_argument("Duplicate or unknown skin section");
        part->skin.build(rest(input.primitive),input,joints,uint32_t(influences.size()));
        joints += input.jointCount;
        influences.insert(influences.end(),input.weights.begin(),input.weights.end());
    }
    // The verified private vertex intervals bound the total storage.
    // Size each vector once, including sparse meshes and duplicated slots.
    size_t tangents{}, colors{}, uv{};
    std::vector<uint8_t> referenced;
    for (const auto& input:morphs) {
        const auto part=std::ranges::lower_bound(parts,input.primitive,{},&Section::primitive);
        if (part==parts.end() || part->primitive!=input.primitive || part->skin || part->morph)
            throw std::invalid_argument("Duplicate or unknown morph section");
        input.rest.validate(part->vertexCount);
        auto& range=part->morph.emplace();
        if (part->indices.size()>=part->vertexCount) {
            referenced.assign(part->vertexCount,0);
            for (auto index:part->indices) referenced[index-part->firstVertex]=1;
            range.dense=std::ranges::find(referenced,0)==referenced.end();
        }
        if (!input.rest.tangents.empty()) range.firstTangent=uint32_t(tangents);
        if (!input.rest.colors.empty()) range.firstColor=uint32_t(colors);
        range.firstUV=uv;
        range.stride=uint32_t(input.rest.additionalUV.size()/part->vertexCount);
        tangents+=input.rest.tangents.size();
        colors+=input.rest.colors.size();
        uv+=input.rest.additionalUV.size();
    }
    attributes.tangents.resize(tangents);
    attributes.colors.resize(colors);
    attributes.additionalUV.resize(uv);
    for (const auto& input:morphs) section(input.primitive)->morph->write(attributes,input.rest);
}

void DeformationLayout::validate(std::span<const Vertex> source, std::span<const uint32_t> stream) const {
    if (source.size() != vertices || stream.size() != indices)
        throw std::invalid_argument("Deformation stream size mismatch");
    for (size_t j = 0; j < reference.size(); ++j) {
        const auto& a = source[first+j];
        const auto& b = reference[j];
        if (a.position != b.position || a.normal != b.normal || a.uv != b.uv || a.uv1 != b.uv1)
            throw std::invalid_argument("Different bind vertex stream");
    }
    std::vector<uint32_t> owner(reference.size(),UINT32_MAX);
    for (const auto& part : parts) {
        auto face = stream.subspan(part.range.firstIndex,part.range.indexCount);
        if (!std::ranges::equal(part.indices,face))
            throw std::invalid_argument("Deformable triangle order changed");
        for (uint32_t j = 0; j < part.vertexCount; ++j) {
            auto& current = owner[part.firstVertex-first+j];
            if (current != UINT32_MAX) throw std::invalid_argument("Overlapping deformation spans");
            current = part.primitive;
        }
    }
    // A vertex that belongs to a deformable section cannot also be read
    // by a rigid primitive, whose bounds and acceleration data stay fixed.
    for (uint32_t i = 0; i < ranges.size(); ++i) {
        const auto& r = ranges[i];
        for (uint32_t index : stream.subspan(r.firstIndex,r.indexCount)) {
            if (index >= vertices) throw std::invalid_argument("Invalid primitive vertex");
            const uint32_t j = index-first;
            if (j < owner.size() && owner[j] != UINT32_MAX && owner[j] != i)
                throw std::invalid_argument("Deformable vertex shared by another primitive");
        }
    }
}

void DeformationLayout::validate(std::span<const MeshPrimitive> primitives) const {
    if (primitives.size() != ranges.size()) throw std::invalid_argument("Deformation layout primitive count mismatch");
    for (size_t i = 0; i < primitives.size(); ++i)
        if (!same(primitives[i].range,ranges[i])) throw std::invalid_argument("Deformation topology mismatch");
    for (const auto& part : parts) {
        if (primitives[part.primitive].topology!=part.topology)
            throw std::invalid_argument("Deformation primitive type mismatch");
        const auto& b = primitives[part.primitive].bounds;
        if (part.bounds.lower != b.lower || part.bounds.upper != b.upper)
            throw std::invalid_argument("Deformation bind bounds mismatch");
    }
}

const DeformationLayout::Section* DeformationLayout::section(uint32_t primitive) const {
    const auto it = std::ranges::lower_bound(parts,primitive,{},&Section::primitive);
    return it != parts.end() && it->primitive == primitive ? &*it : nullptr;
}

std::span<const Vertex> DeformationLayout::rest(uint32_t primitive) const {
    const auto* part = section(primitive);
    if (!part) throw std::invalid_argument("Primitive has no deformation stream");
    return rest().subspan(part->firstVertex-first,part->vertexCount);
}

void DeformationRefit::build(const DeformationLayout& layout, const TriangleHierarchy& tree) {
    work.clear();
    copies.clear();
    corners.clear();
    vertices = uint32_t(layout.rest().size());
    batches.clear();
    batches.reserve(layout.sections().size());
    struct Target { uint32_t address, batch; };
    std::vector<Target> targets;
    for (const auto& section : layout.sections()) {
        const auto first = uint32_t(work.size());
        if (section.topology!=MeshTopology::Triangles) {
            // Preserve section numbering while omitting zero-area geometry
            // from the software triangle acceleration structure.
            batches.push_back({first,0,section.firstVertex-layout.firstVertex(),section.vertexCount,{}});
            continue;
        }
        auto root = std::ranges::find_if(tree.roots,[&](const auto& r) { return same(r.mesh,section.range); });
        if (root == tree.roots.end()) throw std::invalid_argument("No hierarchy for a deformable primitive");
        auto visit = [&](auto& recurse, uint32_t i, uint32_t depth) -> void {
            if (depth > TriangleHierarchy::stackDepth) throw std::invalid_argument("Invalid refit tree depth");
            const auto& node = tree.nodes.at(i);
            uint32_t index = 0;
            if (node.count) {
                index = uint32_t(corners.size());
                for (uint32_t j = 0; j < node.count; ++j) {
                    auto t = tree.triangles.at(size_t(node.first)+j);
                    for (int k = 0; k < 3; ++k)
                        corners.push_back(section.indices.at(3ull*t+k)-layout.firstVertex());
                }
            } else {
                recurse(recurse,node.first,depth+1);
                recurse(recurse,node.first+1,depth+1);
            }
            work.push_back({i,node.first,node.count,index});
            targets.push_back({i,uint32_t(batches.size())});
        };
        visit(visit,root->node,1);
        batches.push_back({first,uint32_t(work.size())-first,section.firstVertex-layout.firstVertex(),
                           section.vertexCount,{}});
    }
    std::ranges::sort(targets,{},&Target::address);
    for (uint32_t i = 0; i < targets.size(); ++i) {
        const auto [address,batch] = targets[i];
        if (i && address == targets[i-1].address)
            throw std::invalid_argument("Shared hierarchy nodes in deformable sections");
        const bool adjacent = i && address == targets[i-1].address+1;
        if (adjacent) ++copies.back().count;
        else copies.push_back({i,address,1});
        auto& ranges = batches[batch].ranges;
        if (adjacent && batch == targets[i-1].batch) ++ranges.back().count;
        else ranges.push_back({i,address,1});
    }
    auto slot = [&](uint32_t address) {
        return uint32_t(std::ranges::lower_bound(targets,address,{},&Target::address)-targets.begin());
    };
    for (auto& t : work) {
        t.slot = slot(t.slot);
        if (!t.count) t.input = slot(t.first);
    }
}

void DeformationRefit::evaluate(std::span<const Vertex> posed, std::span<HierarchyNode> output) const {
    if (posed.size() != vertices || output.size() != work.size())
        throw std::invalid_argument("Incompatible hierarchy refit streams");
    evaluate(work,posed,0,output);
}

std::span<const DeformationRefit::Copy> DeformationRefit::evaluateSection(
        size_t section, std::span<const Vertex> posed, std::span<HierarchyNode> output) const {
    const auto& batch = batches.at(section);
    if (posed.size() != batch.vertices || output.size() != work.size())
        throw std::invalid_argument("Incompatible section refit streams");
    evaluate(std::span(work).subspan(batch.first,batch.count),posed,batch.vertex,output);
    return batch.ranges;
}

void DeformationRefit::evaluate(std::span<const Task> tasks, std::span<const Vertex> posed, uint32_t origin,
                                std::span<HierarchyNode> output) const {
    for (const auto& task : tasks) {
        Bounds bounds;
        if (task.count) {
            const auto* indices = corners.data()+task.input;
            bounds.lower = bounds.upper = posed[indices[0]-origin].position;
            for (size_t j = 1; j < 3ull*task.count; ++j) {
                const auto p = posed[indices[j]-origin].position;
                bounds.lower = glm::min(bounds.lower,p);
                bounds.upper = glm::max(bounds.upper,p);
            }
        } else {
            // Siblings have consecutive addresses, even if a loaded tree
            // stores its descendants before the parent or in separate runs.
            const auto& a = output[task.input];
            const auto& b = output[task.input+1];
            bounds = {glm::min(a.lower,b.lower),glm::max(a.upper,b.upper)};
        }
        output[task.slot] = {bounds.lower,task.first,bounds.upper,task.count};
    }
}

} // namespace cosmic
