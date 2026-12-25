#include "StandardModel.hpp"
#include <Assets/TextureMips.hpp>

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

// The material table has a neutral default for the standard descriptor
// layout. No geometry, texture pages, mesh slots or instances are authored.
Model::Model(BackgroundOnly) : materials{opaque(0)} {}

Model::Model(std::span<const MeshSource> sources, std::span<const TextureLayer> layers,
             std::span<const SceneMaterial> table, float density, std::stop_token stop, TexturePlan textures)
    : detail(std::move(textures.source)), native(std::move(textures.native)) {
    checkpoint(stop);
    // A light-only stage can still own native projection textures.
    if (layers.empty() || table.empty() ||
        sources.size() > UINT32_MAX || layers.size() > UINT32_MAX || table.size() > UINT32_MAX)
        throw std::invalid_argument("A model needs addressable texture layers and materials");
    if (!(density >= 0 && std::isfinite(density))) throw std::invalid_argument("Invalid chart density");
    materials.assign(table.begin(),table.end());
    for (auto& m : materials)
        if (m.alphaCutoff > 0) m.parameters.w = m.alphaCutoff;
    validateTable(materials,uint32_t(layers.size()));
    if (native) for (auto& m:materials) {
        const auto layer=uint32_t(m.parameters.x);
        if (layer>=native->layers.size() || !native->layers[layer].active) continue;
        const auto& optics=native->layers[layer].factors.physical;
        // A volume boundary is oriented even for a double-sided source.
        // Interior traversal selects the exit face independently.
        if ((optics.surface[2]>0 || native->layers[layer].motion.thickness) && m.transmission) m.frontOnly=true;
        if (m.parameters.y==float(MaterialKind::opaque) && (optics.mask&MaterialOptics::diffuseBit))
            m.diffuseTransmission=true;
    }
    opaqueOnly = std::ranges::none_of(materials,&SceneMaterial::needsCoverageTest);
    thinSheets = std::ranges::any_of(materials,&SceneMaterial::pairedLighting);
    colorSize = detail ? textures.residentSide : layers[0].color.size;
    surfaceSize = detail ? textures.residentSide : layers[0].surface.size;
    if (detail && (!mips::contains(detail->colorSide,colorSize) || !mips::contains(detail->surfaceSide,surfaceSize)))
        throw std::invalid_argument("Invalid resident mip dimensions");
    // Allocate each contiguous upload stream once. With imported assets
    // several hundred MB may coexist with the current live model.
    size_t vertexCount{}, indexCount{}, partCount{}, wordCount{}, tintCount{}, tangentCount{}, uvCount{};
    const bool cooked = !sources.empty() && sources[0].charts != nullptr;
    for (const auto& source : sources) {
        const auto parts = std::max<size_t>(1,source.sections.size());
        if (source.vertices.empty() || source.indices.empty() ||
            (!source.topologies.empty() && source.topologies.size()!=parts) ||
            source.vertices.size() > UINT32_MAX-vertexCount || source.indices.size() > UINT32_MAX-indexCount ||
            parts > UINT32_MAX-partCount)
            throw std::invalid_argument("Empty or unaddressable model geometry");
        if (cooked != bool(source.charts)) throw std::invalid_argument("Incomplete model charts");
        vertexCount += source.vertices.size();
        if (!source.colors.empty() && source.colors.size()!=source.vertices.size())
            throw std::invalid_argument("Vertex colors must align with the mesh");
        if ((!source.tangents.empty() && source.tangents.size()!=source.vertices.size()) ||
            source.additionalUV.size()%source.vertices.size()!=0 ||
            source.additionalUV.size()/source.vertices.size()>maxVertexTextureCoordinates-2)
            throw std::invalid_argument("Mesh attributes must align with the vertex stream");
        tintCount+=source.colors.size();
        tangentCount+=source.tangents.size();
        uvCount+=source.additionalUV.size();
        indexCount += source.indices.size();
        partCount += parts;
        if (cooked) {
            if (!density || !(source.chartDensity >= 0 && std::isfinite(source.chartDensity)) ||
                source.charts->ranges.size() != parts ||
                source.charts->words.size() >= UINT32_MAX-wordCount)
                throw std::invalid_argument("Invalid model chart dimensions");
            wordCount += source.charts->words.size();
        }
    }
    vertices.reserve(vertexCount);
    vertexColors.reserve(tintCount);
    vertexTangents.reserve(tangentCount);
    additionalUV.reserve(uvCount);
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
    reserve(color,size_t(mips::rgbaBytes(colorSize)));
    reserve(surface,size_t(mips::rgbaBytes(surfaceSize)));
    auto append = [&](std::vector<uint8_t>& destination, uint32_t size, TextureArray input, bool srgb) {
        if (!detail) return appendLayer(destination,size,input);
        if (input.size!=(srgb ? detail->colorSide : detail->surfaceSide))
            throw std::invalid_argument("Texture layer dimensions differ from their streaming source");
        const auto start=destination.size();
        destination.resize(start+size_t(size)*size*4);
        mips::reduce(input.rgba,input.size,std::span(destination).subspan(start),size,srgb);
    };
    struct Auxiliary { uint32_t lighting{}, reflectance{}; };
    std::vector<Auxiliary> slots(layers.size());
    uint32_t lightingCount{};
    auto auxiliary = [&](TextureArray texture) -> uint32_t {
        if (texture.rgba.empty()) return 0;
        if (!lightingSize) lightingSize=texture.size;
        appendLayer(lighting,lightingSize,texture);
        return ++lightingCount;
    };
    for (const auto& layer : layers) {
        checkpoint(stop);
        append(color,colorSize,layer.color,true);
        append(surface,surfaceSize,layer.surface,false);
        slots[size_t(&layer-layers.data())]={auxiliary(layer.lighting),auxiliary(layer.reflectance)};
    }
    for (auto& material:materials) {
        const auto maps=slots[uint32_t(material.parameters.x)];
        material.lightingLayer=maps.lighting;
        material.reflectanceLayer=maps.reflectance;
    }
    if (lightingCount) validateTable(materials,uint32_t(layers.size()));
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
            const auto mode=source.topologies.empty() ? MeshTopology::Triangles : source.topologies[slot];
            if (part.firstIndex != next || !validElements(mode,part.indexCount) ||
                part.indexCount > source.indices.size()-next)
                throw std::invalid_argument("Mesh sections must partition a complete primitive stream in index order");
            const auto span = source.indices.subspan(next,part.indexCount);
            const auto bounds = sectionBounds(source.vertices,span,stop);
            if (!next) asset.bounds = bounds;
            asset.bounds.lower = glm::min(asset.bounds.lower,bounds.lower);
            asset.bounds.upper = glm::max(asset.bounds.upper,bounds.upper);
            const MeshRange range{uint32_t(indices.size()) + next,part.indexCount};
            primitives.push_back({range,bounds,slot++,mode});
            if (cooked) {
                const auto& chart = source.charts->ranges[slot-1];
                if (chart.mesh.firstIndex != part.firstIndex || chart.mesh.indexCount != part.indexCount ||
                    chart.density != (source.chartDensity ? source.chartDensity : density))
                    throw std::invalid_argument("Cooked chart does not match model section");
            } else if (density > 0) charts.push_back({range,density,true,mode});
            next += part.indexCount;
        }
        if (next != source.indices.size()) throw std::invalid_argument("Mesh sections leave unused indices");
        if (cooked) atlas.appendCooked(*source.charts,uint32_t(indices.size()),stop,source.topologies);
        if (!source.tangents.empty()) {
            tangentRanges.push_back({uint32_t(vertices.size()),uint32_t(source.tangents.size())});
            vertexTangents.insert(vertexTangents.end(),source.tangents.begin(),source.tangents.end());
        }
        if (!source.additionalUV.empty()) {
            uvRanges.push_back({uint32_t(vertices.size()),uint32_t(source.vertices.size()),
                                uint32_t(source.additionalUV.size()/source.vertices.size())});
            additionalUV.insert(additionalUV.end(),source.additionalUV.begin(),source.additionalUV.end());
        }
        if (!source.colors.empty()) {
            const auto first=uint32_t(vertices.size());
            const auto count=uint32_t(source.colors.size());
            if (!vertexColorRanges.empty() && vertexColorRanges.back().firstVertex+vertexColorRanges.back().count==first)
                vertexColorRanges.back().count+=count;
            else vertexColorRanges.push_back({first,count});
            vertexColors.insert(vertexColors.end(),source.colors.begin(),source.colors.end());
        }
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
            return primitive.topology==MeshTopology::Triangles && primitive.range.indexCount <= Geometry::angularTriangleLimit*3;
        });
    if (!charts.empty()) atlas = SurfaceAtlas::bake(vertices,indices,charts,stop);
}

std::unique_ptr<RenderScene> Model::createScene(std::shared_ptr<const DeformationLayout> layout) const {
    return createScene(std::move(layout),{});
}

std::unique_ptr<RenderScene> Model::createScene(std::shared_ptr<const DeformationLayout> layout,
                                               std::vector<MaterialPose> initialProperties) const {
    return std::make_unique<RenderScene>(meshes,primitives,materials,std::move(layout),library,
                                         std::move(initialProperties));
}

Geometry Model::geometry(const Environment* sky) const & {
    Geometry result{vertices,indices,{colorSize,color},{surfaceSize,surface},sky};
    result.vertexColorRanges=vertexColorRanges;
    result.vertexColors=vertexColors;
    result.tangentRanges=tangentRanges;
    result.vertexTangents=vertexTangents;
    result.uvRanges=uvRanges;
    result.additionalUV=additionalUV;
    result.alphaTests=std::ranges::any_of(materials,[](const auto& m){return m.animatedCutoff || m.alphaCutoff>0;});
    result.singleSided=std::ranges::any_of(materials,&SceneMaterial::frontOnly);
    result.nativeTextures=native;
    if (native) result.surfaceMaterials=Geometry::SurfaceMaterials::collect(materials,native->layers.size());
    result.extendedMaterials=native || std::ranges::any_of(materials,&SceneMaterial::extended);
    result.transmissiveMaterials=std::ranges::any_of(materials,&SceneMaterial::transmission);
    result.prewarmOverlays=std::ranges::any_of(materials,&SceneMaterial::usesBlendPipeline);
    if (!lighting.empty()) result.lighting={lightingSize,lighting};
    result.textures=detail;
    if (!atlas.ranges.empty()) result.surfaces = &atlas;
    result.backgroundOnly=meshes.empty();
    if (!result.backgroundOnly)
        result.softwareGeometry = [this] { return TriangleHierarchy::build(vertices,indices,primitives); };
    result.library = library;
    result.opaqueQueries = opaqueOnly;
    result.thinSheets = thinSheets;
    result.angularEmitters = angularEmitters;
    result.rayPrimitives = primitives;
    return result;
}

} // namespace cosmic::standard
