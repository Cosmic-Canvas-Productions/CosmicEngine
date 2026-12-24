#include "StandardModel.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace cosmic::standard {
namespace {

void checkpoint(const std::stop_token& stop) {
    if (stop.stop_requested()) throw std::runtime_error("Model preparation cancelled");
}

void appendLayer(std::vector<uint8_t>& destination, uint32_t size, TextureArray input) {
    if (!size || size != input.size || size > std::numeric_limits<size_t>::max()/4/size ||
        input.rgba.size() != size_t(size)*size*4)
        throw std::invalid_argument("Each texture layer needs one complete, consistently sized RGBA square");
    destination.insert(destination.end(),input.rgba.begin(),input.rgba.end());
}

template<class V> bool finite(const V& value) {
    for (int i = 0; i < value.length(); ++i)
        if (!std::isfinite(value[i])) return false;
    return true;
}

Bounds sectionBounds(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                     const std::stop_token& stop) {
    Bounds result{glm::vec3(std::numeric_limits<float>::max()),glm::vec3(std::numeric_limits<float>::lowest())};
    for (size_t j = 0; j < indices.size(); ++j) {
        if (!(j&65535)) checkpoint(stop);
        const auto i = indices[j];
        if (i >= vertices.size()) throw std::invalid_argument("Mesh index exceeds its local vertex stream");
        result.lower = glm::min(result.lower,vertices[i].position);
        result.upper = glm::max(result.upper,vertices[i].position);
    }
    return result;
}

} // namespace

Model::Model(std::span<const MeshSource> sources, std::span<const TextureLayer> layers,
             std::span<const SceneMaterial> table, float density, std::stop_token stop) {
    checkpoint(stop);
    if (sources.empty() || layers.empty() || table.empty() ||
        sources.size() > UINT32_MAX || layers.size() > UINT32_MAX || table.size() > UINT32_MAX)
        throw std::invalid_argument("A model needs addressable meshes, texture layers and materials");
    if (!(density >= 0 && std::isfinite(density))) throw std::invalid_argument("Invalid chart density");
    materials.assign(table.begin(),table.end());
    for (auto& m : materials)
        if (m.alphaCutoff > 0) m.parameters.w = m.alphaCutoff;
    validateTable(materials,uint32_t(layers.size()));
    opaqueOnly = std::ranges::none_of(materials,[](const auto& m) { return m.alphaCutoff > 0; });
    thinSheets = std::ranges::any_of(materials,&SceneMaterial::thinSheet);
    colorSize = layers[0].color.size;
    surfaceSize = layers[0].surface.size;
    // Allocate each contiguous upload stream once. With imported assets
    // several hundred MB may coexist with the current live model.
    size_t vertexCount{}, indexCount{}, partCount{}, wordCount{};
    const bool cooked = sources[0].charts != nullptr;
    for (const auto& source : sources) {
        const auto parts = std::max<size_t>(1,source.sections.size());
        if (source.vertices.empty() || source.indices.empty() ||
            source.vertices.size() > UINT32_MAX-vertexCount || source.indices.size() > UINT32_MAX-indexCount ||
            parts > UINT32_MAX-partCount)
            throw std::invalid_argument("Empty or unaddressable model geometry");
        if (cooked != bool(source.charts)) throw std::invalid_argument("Incomplete model charts");
        vertexCount += source.vertices.size();
        indexCount += source.indices.size();
        partCount += parts;
        if (cooked) {
            if (!density || source.charts->ranges.size() != parts ||
                source.charts->words.size() >= UINT32_MAX-wordCount)
                throw std::invalid_argument("Invalid model chart dimensions");
            wordCount += source.charts->words.size();
        }
    }
    vertices.reserve(vertexCount);
    indices.reserve(indexCount);
    primitives.reserve(partCount);
    if (cooked) {
        atlas.words.reserve(wordCount);
        atlas.ranges.reserve(partCount);
    }
    auto reserve = [&](std::vector<uint8_t>& destination, size_t count) {
        if (count > destination.max_size()/layers.size()) throw std::length_error("Too many texture bytes");
        destination.reserve(count*layers.size());
    };
    reserve(color,layers.front().color.rgba.size());
    reserve(surface,layers.front().surface.rgba.size());
    for (const auto& layer : layers) {
        checkpoint(stop);
        appendLayer(color,colorSize,layer.color);
        appendLayer(surface,surfaceSize,layer.surface);
    }
    meshes.reserve(sources.size());
    std::vector<SurfaceAtlas::Request> charts;
    for (const auto& source : sources) {
        for (size_t j = 0; j < source.vertices.size(); ++j) {
            if (!(j&65535)) checkpoint(stop);
            const auto& v = source.vertices[j];
            const float length2 = glm::dot(v.normal,v.normal);
            if (!finite(v.position) || !finite(v.uv) || !finite(v.uv1) ||
                !(length2 > 1e-20f && std::isfinite(length2)))
                throw std::invalid_argument("Model needs finite positions, UVs and nonzero normals");
        }
        const MeshRange all{0,uint32_t(source.indices.size())};
        const auto parts = source.sections.empty() ? std::span<const MeshRange>(&all,1) : source.sections;
        MeshAsset asset{{},uint32_t(meshes.size()),uint32_t(primitives.size()),uint32_t(parts.size()),2};
        uint32_t next = 0, slot = 0;
        for (const auto& part : parts) {
            if (part.firstIndex != next || !part.indexCount || part.indexCount%3 ||
                part.indexCount > source.indices.size()-next)
                throw std::invalid_argument("Mesh sections must partition a triangle list in index order");
            const auto span = source.indices.subspan(next,part.indexCount);
            const auto bounds = sectionBounds(source.vertices,span,stop);
            if (!next) asset.bounds = bounds;
            asset.bounds.lower = glm::min(asset.bounds.lower,bounds.lower);
            asset.bounds.upper = glm::max(asset.bounds.upper,bounds.upper);
            const MeshRange range{uint32_t(indices.size()) + next,part.indexCount};
            primitives.push_back({range,bounds,slot++});
            if (cooked) {
                const auto& chart = source.charts->ranges[slot-1];
                if (chart.mesh.firstIndex != part.firstIndex || chart.mesh.indexCount != part.indexCount ||
                    chart.density != density)
                    throw std::invalid_argument("Cooked chart does not match model section");
            } else if (density > 0) charts.push_back({range,density});
            next += part.indexCount;
        }
        if (next != source.indices.size()) throw std::invalid_argument("Mesh sections leave unused indices");
        if (cooked) atlas.appendCooked(*source.charts,uint32_t(indices.size()),stop);
        for (size_t j = 0; j < source.indices.size(); ++j) {
            if (!(j&65535)) checkpoint(stop);
            indices.push_back(uint32_t(vertices.size()) + source.indices[j]);
        }
        for (auto input = source.vertices; !input.empty();) {
            checkpoint(stop);
            auto chunk = input.first(std::min<size_t>(input.size(),65536));
            vertices.insert(vertices.end(),chunk.begin(),chunk.end());
            input = input.subspan(chunk.size());
        }
        meshes.push_back(asset);
    }
    angularEmitters = std::ranges::any_of(materials,&SceneMaterial::emissive) &&
        std::ranges::any_of(primitives,[](const MeshPrimitive& primitive) {
            return primitive.range.indexCount <= Geometry::angularTriangleLimit*3;
        });
    if (!charts.empty()) atlas = SurfaceAtlas::bake(vertices,indices,charts,stop);
}

std::unique_ptr<RenderScene> Model::createScene() const {
    return std::make_unique<RenderScene>(meshes,primitives,materials,nullptr,library);
}

Geometry Model::geometry(const Environment* sky) const & {
    Geometry result{vertices,indices,{colorSize,color},{surfaceSize,surface},sky};
    if (!atlas.ranges.empty()) result.surfaces = &atlas;
    result.softwareGeometry = [this] { return TriangleHierarchy::build(vertices,indices,primitives); };
    result.library = library;
    result.opaqueQueries = opaqueOnly;
    result.thinSheets = thinSheets;
    result.angularEmitters = angularEmitters;
    result.rayPrimitives = primitives;
    return result;
}

} // namespace cosmic::standard
