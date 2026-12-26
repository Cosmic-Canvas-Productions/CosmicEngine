#include "RenderScene.hpp"
#include "Emitters.hpp"
#include "InstanceTransform.hpp"
#include <Assets/TextureExpression.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace cosmic {
namespace {
std::atomic_uint64_t nextScene{1};

bool validProperties(const MaterialPose& pose) {
    for (const auto& factor:pose.factors)
        for (int i=0;i<4;++i) if (!std::isfinite(factor[i])) return false;
    for (int i=0;i<3;++i)
        if (!std::isfinite(pose.emission[i]) || pose.emission[i]<0) return false;
    return validAlphaCutoff(pose.cutoff) && pose.transforms.size()<=maxTextureCoordinates+TextureExpressions::maxSteps &&
           std::ranges::all_of(pose.transforms,&MaterialPose::Transform::valid);
}

bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid(Bounds box) {
    return finite(box.lower) && finite(box.upper) && glm::all(glm::lessThanEqual(box.lower, box.upper));
}

} // namespace

RenderScene::~RenderScene() = default;

void Geometry::configureMaterials(std::span<const SceneMaterial> materials) {
    surfaceMaterials=SurfaceMaterials::collect(materials,nativeTextures ? nativeTextures->layers.size() : 0);
    extendedMaterials=bool(nativeTextures);
    opaqueQueries=true;
    alphaTests=singleSided=thinSheets=transmissiveMaterials=prewarmOverlays=false;
    for (const auto& m : materials) {
        extendedMaterials |= m.extended();
        opaqueQueries &= !m.needsCoverageTest();
        alphaTests |= m.animatedCutoff || m.alphaCutoff>0;
        singleSided |= m.frontOnly;
        thinSheets |= m.pairedLighting();
        transmissiveMaterials |= m.transmission;
        prewarmOverlays |= m.usesBlendPipeline();
    }
}

Geometry::SurfaceMaterials Geometry::SurfaceMaterials::collect(std::span<const SceneMaterial> materials, size_t layers) {
    if (!layers || !std::ranges::any_of(materials,&SceneMaterial::cameraOnlyOverlay)) return {};
    SurfaceMaterials result;
    result.sources.resize(layers);
    for (const auto& m : materials) {
        if (m.cameraOnlyOverlay()) continue;
        // Multiple material records can share one immutable source.
        // One non-overlay use is enough to keep all its features.
        const auto source=m.parameters.x;
        if (!(source>=0 && source < double(layers)) || source!=std::floor(source)) return {};
        result.sources[size_t(source)]=1;
        result.candidates |= m.needsCoverageTest();
        result.alphaTests |= m.animatedCutoff || m.alphaCutoff>0;
        result.singleSided |= m.frontOnly;
    }
    return result;
}

void RenderScene::setMaterialLights(std::unique_ptr<MaterialLights> lights) {
    emission=std::move(lights);
    ++emissionVersion;
}

RenderScene::Placement RenderScene::place(const glm::mat4& world, Bounds local) {
    if (world[0].w != 0 || world[1].w != 0 || world[2].w != 0 || world[3].w != 1)
        throw std::invalid_argument("Expected affine instance transform");
    const auto linear = glm::mat3(world);
    const auto normal = cosmic::instance::normalTransform(linear);
    const auto center = glm::vec3(world * glm::vec4((local.lower + local.upper) * 0.5f, 1));
    const auto half = (local.upper - local.lower) * 0.5f;
    const auto radius = glm::abs(linear[0]) * half.x + glm::abs(linear[1]) * half.y + glm::abs(linear[2]) * half.z;
    if (!valid({center - radius, center + radius}) || !finite(normal[0]) || !finite(normal[1]) || !finite(normal[2]))
        throw std::invalid_argument("Invalid transformed bounds or normals");
    return {normal,{center-radius,center+radius}};
}

InstanceData RenderScene::transformInstance(const glm::mat4& world, Bounds local) {
    const auto next = place(world,local);
    return {world,world,next.normal,{next.bounds.lower,0},{next.bounds.upper,0},{}};
}

RenderScene::RenderScene(std::vector<MeshAsset> meshAssets, std::vector<MeshPrimitive> parts,
                         std::vector<SceneMaterial> materials, std::shared_ptr<const DeformationLayout> layout,
                         GeometryKey resources,std::vector<MaterialPose> initialProperties)
    : sceneId(nextScene++), library(std::move(resources)), meshes(std::move(meshAssets)),
      primitives(std::move(parts)), table(std::move(materials)), properties(std::move(initialProperties)),
      shapes(std::move(layout)) {
    if (shapes) {
        shapes->validate(primitives);
        const auto rest = shapes->rest();
        posed.assign(rest.begin(),rest.end());
        attributes=shapes->restAttributes();
        palette.resize(shapes->jointCount());
        if (std::ranges::any_of(shapes->sections(),[](const auto& section){return !section.skin.dual.empty();}))
            orientation.resize(palette.size(),glm::dmat3(1));
        sectionState.resize(primitives.size());
        meshMotion.resize(meshes.size());
        primitiveMotion.resize(primitives.size());
    }
    if (table.empty() || table.size() > UINT32_MAX)
        throw std::invalid_argument("Invalid scene material table");
    if (properties.size()>table.size() || properties.size()>(1u<<24))
        throw std::invalid_argument("Invalid material pose directory");
    const auto animated=std::span(table).last(properties.size());
    for (size_t i=0;i<properties.size();++i) {
        const auto& pose=properties[i];
        if (!validProperties(pose) || pose.cutoff!=animated[i].alphaCutoff || pose.emission!=animated[i].emission)
            throw std::invalid_argument("Invalid initial material pose");
        propertyRows=std::max(propertyRows,MaterialPose::rows+2*uint32_t(pose.transforms.size()));
    }
    for (auto& material : table) {
        const float cutoff = material.alphaCutoff;
        if (!validAlphaCutoff(cutoff) || (cutoff > 0 && material.alphaBlend && !material.transmission))
            throw std::invalid_argument("Invalid material coverage or mixed blend and cutout modes");
        if (material.transmission && (!material.alphaBlend || material.castShadow || material.sourceAlpha ||
                material.pane || material.decal || material.thinSheet || material.emissive ||
                (cutoff>0 && material.parameters.z!=0)))
            throw std::invalid_argument("Transmission requires separate coverage and ordered compositing");
        if (material.emissive && (cutoff > 0 || !material.castShadow || material.alphaBlend || material.thinSheet))
            throw std::invalid_argument("Mesh emitters require opaque triangle visibility");
        if (material.sourceAlpha && (!material.alphaBlend || material.castShadow || material.pane ||
                                     material.decal || material.thinSheet || material.emissive))
            throw std::invalid_argument("Ordered transparency requires a separate alpha-blended material");
        if (material.decal && (!material.alphaBlend || material.castShadow || material.pane ||
                               material.thinSheet || material.emissive))
            throw std::invalid_argument("Decals require non-shadowing blended geometry");
        if (material.pane && (cutoff > 0 || !material.alphaBlend || material.castShadow || material.thinSheet ||
                material.emissive || !(-material.parameters.z >= 1 && -material.parameters.z <= 3 &&
                                      -material.parameters.w >= 0 && -material.parameters.w <= 10000)))
            throw std::invalid_argument("Panes require a separate transparent material with valid optical parameters");
        if (cutoff > 0) material.parameters.w = cutoff;
    }
    for (size_t i=0;i<meshes.size();++i) {
        const auto& mesh=meshes[i];
        if (!valid(mesh.bounds) || !mesh.primitiveCount || mesh.firstPrimitive > primitives.size() ||
            mesh.primitiveCount > primitives.size() - mesh.firstPrimitive)
            throw std::invalid_argument("Invalid scene mesh");
        if (shapes) meshMotion[i].fullyDeformable=true;
        for (uint32_t j = 0; j < mesh.primitiveCount; ++j) {
            const auto& p = primitives[mesh.firstPrimitive + j];
            if (shapes && !shapes->section(mesh.firstPrimitive+j)) meshMotion[i].fullyDeformable=false;
            if (!valid(p.bounds) || !validElements(p.topology,p.range.indexCount) ||
                glm::any(glm::lessThan(p.bounds.lower, mesh.bounds.lower)) ||
                glm::any(glm::greaterThan(p.bounds.upper, mesh.bounds.upper)))
                throw std::invalid_argument("Invalid scene primitive");
        }
    }
}

bool RenderScene::contains(InstanceHandle handle) const {
    return handle.scene == sceneId && handle.slot < data.size() && data[handle.slot].identity.w &&
           data[handle.slot].identity.y == handle.generation;
}

void RenderScene::require(InstanceHandle handle) const {
    if (!contains(handle)) throw std::invalid_argument("Stale or foreign instance handle");
}

const InstanceData& RenderScene::instance(InstanceHandle handle) const {
    require(handle);
    return data[handle.slot];
}

bool RenderScene::castsShadow(uint32_t slot) const {
    return std::ranges::any_of(slots[slot].bindings, [&](uint32_t m) { return table[m].castShadow; });
}

bool RenderScene::emits(uint32_t slot) const {
    return std::ranges::any_of(slots[slot].bindings, [&](uint32_t m) { return table[m].emissive; });
}

bool RenderScene::blended(uint32_t slot) const {
    return std::ranges::any_of(slots[slot].bindings, [&](uint32_t m) { return table[m].alphaBlend; });
}

void RenderScene::includeOverlay(const InstanceData& record) noexcept {
    const Bounds box{glm::vec3(record.lower),glm::vec3(record.upper)};
    if (overlayCount < movedOverlays.size()) movedOverlays[overlayCount++] = box;
    else {
        auto& tail = movedOverlays.back();
        tail.lower = glm::min(tail.lower,box.lower);
        tail.upper = glm::max(tail.upper,box.upper);
    }
}

void RenderScene::checkBindings(uint32_t mesh, std::span<const uint32_t> bindings) const {
    const auto& asset = meshes.at(mesh);
    if (bindings.size() != asset.primitiveCount ||
        std::ranges::any_of(bindings, [&](uint32_t m) { return m >= table.size(); }))
        throw std::invalid_argument("Invalid instance material bindings");
}

InstanceHandle RenderScene::add(uint32_t mesh, const glm::mat4& world, std::span<const uint32_t> bindings) {
    checkBindings(mesh,bindings);
    auto record = transformInstance(world, meshes[mesh].bounds);
    // Copy first, since duplicate() may point into the slot array being grown.
    return attach(mesh,record,{bindings.begin(),bindings.end()});
}

InstanceHandle RenderScene::attach(uint32_t mesh, InstanceData record, std::vector<uint32_t> overrides) {
    uint32_t index, generation;
    if (freeSlots.empty()) {
        if (data.size() >= UINT32_MAX) throw std::length_error("Scene slot limit");
        index = static_cast<uint32_t>(data.size());
        generation = 1;
        data.push_back(record);
        try {
            slots.emplace_back();
        } catch (...) {
            data.pop_back();
            throw;
        }
    } else {
        index = freeSlots.back();
        freeSlots.pop_back();
        generation = data[index].identity.y + 1;
        data[index] = record;
    }
    data[index].identity = {index, generation, mesh, 1};
    // New instances cannot inherit an older local pose from a sibling.
    if (shapes && meshMotion[mesh].revision) {
        data[index].upper.w = 1;
        if (sectionState[meshes[mesh].firstPrimitive].reflected) data[index].lower.w = -1;
    }
    ++version;
    slots[index] = {std::move(overrides), version, version, false};
    ++topologyVersion;
    ++instanceVersion;
    ++worldVersion;
    topologyChanged = true;
    if (castsShadow(index)) ++shadowVersion;
    if (emits(index)) ++emissionVersion;
    return {sceneId, index, generation};
}

InstanceHandle RenderScene::duplicate(InstanceHandle source, const glm::mat4& world) {
    require(source);
    const auto copy=add(data[source.slot].identity.z,world,slots[source.slot].bindings);
    showInstance(copy.slot,data[source.slot].visible());
    return copy;
}

void RenderScene::remove(InstanceHandle handle) {
    require(handle);
    const auto position = slots[handle.slot].source;
    retire(handle.slot);
    if (position != UINT32_MAX) {
        indexed.erase(indexed.begin()+position);
        for (size_t j = position; j < indexed.size(); ++j)
            slots[indexed[j].slot].source = uint32_t(j);
    }
}

void RenderScene::retire(uint32_t i) {
    // A failed allocation must leave the old instance and all revisions
    // intact. Never recycle a slot whose generation would wrap.
    if (data[i].identity.y != UINT32_MAX) freeSlots.push_back(i);
    if (castsShadow(i)) ++shadowVersion;
    if (emits(i)) ++emissionVersion;
    data[i].identity.w = 0;
    slots[i] = {{}, ++version, 0, false};
    ++topologyVersion;
    ++instanceVersion;
    ++worldVersion;
    topologyChanged = true;
}

std::span<const Vertex> RenderScene::materialize(const DeformationLayout::Section& part) const {
    const auto offset = part.firstVertex-shapes->firstVertex();
    auto output = std::span(posed).subspan(offset,part.vertexCount);
    const auto& skin = part.skin;
    if (skin && sectionState[part.primitive].pendingSkin) {
        const auto weights = shapes->skinWeights().subspan(skin.firstWeight,part.vertexCount);
        skin.apply(shapes->rest().subspan(offset,part.vertexCount),weights,
                   jointTransforms().subspan(skin.firstJoint,skin.jointCount),output,
                   skin.dual.empty() ? std::span<const glm::dmat3>{} : jointBases().subspan(skin.firstJoint,skin.jointCount));
        sectionState[part.primitive].pendingSkin = false;
        --pendingSkins;
    }
    return output;
}

std::span<const Vertex> RenderScene::posedVertices() const {
    if (pendingSkins)
        for (const auto& part : shapes->sections()) {
            if (sectionState[part.primitive].pendingSkin) materialize(part);
            if (!pendingSkins) break;
        }
    return posed;
}

std::span<const Vertex> RenderScene::posedSection(uint32_t primitive) const {
    const auto* part = shapes ? shapes->section(primitive) : nullptr;
    if (!part) throw std::invalid_argument("Primitive has no deformation stream");
    return materialize(*part);
}

std::span<const Vertex> RenderScene::directPose(uint32_t primitive) const {
    const auto* part = shapes ? shapes->section(primitive) : nullptr;
    if (!part || part->skin) throw std::invalid_argument("Primitive has no direct vertex stream");
    return std::span(posed).subspan(part->firstVertex-shapes->firstVertex(),part->vertexCount);
}

MorphAttributes RenderScene::morphAttributes(uint32_t primitive) const {
    const auto* part=shapes ? shapes->section(primitive) : nullptr;
    if (!part || !part->morph) throw std::invalid_argument("Primitive has no morph stream");
    return part->morph->read(attributes,part->vertexCount);
}

void RenderScene::setTransform(InstanceHandle handle, const glm::mat4& world) {
    require(handle);
    const auto i = handle.slot;
    auto& old = data[i];
    if (old.world == world) return;
    moveInstance(i,world,place(world,meshes[old.identity.z].bounds));
}

void RenderScene::moveInstance(uint32_t i, const glm::mat4& world, const Placement& placement) {
    auto& old = data[i];
    // Before the first submission there is no prior position to reproject.
    if (old.visible() && slots[i].created <= submittedVersion) {
        if (!slots[i].moved) moving.push_back(i);
        slots[i].moved = true;
    } else old.previous = world;
    // A translated overlay can reveal one part of a static wall while
    // covering another. Neither its depth nor its velocity reaches TAA.
    const bool overlay = old.visible() && blended(i);
    if (overlay) includeOverlay(old);
    slots[i].revision = ++version;
    old.world = world;
    old.normal = placement.normal;
    old.lower = {placement.bounds.lower,old.lower.w};
    old.upper = {placement.bounds.upper,old.upper.w};
    ++instanceVersion;
    // Showing a parked instance publishes its current transform, bounds
    // and motion origin together. Until then it cannot affect transport.
    if (!old.visible()) return;
    if (overlay) includeOverlay(old);
    ++worldVersion;
    if (castsShadow(i)) ++shadowVersion;
    if (emits(i)) ++emissionVersion;
}

void RenderScene::setVisible(InstanceHandle handle, bool visible) {
    require(handle);
    showInstance(handle.slot,visible);
}

void RenderScene::showInstance(uint32_t i, bool visible) noexcept {
    auto& record=data[i];
    if (record.visible()==visible) return;
    auto& slot=slots[i];
    if (blended(i)) includeOverlay(record);
    record.identity.w=visible ? 1u : 2u;
    record.previous=record.world;
    if (visible && shapes && meshMotion[record.identity.z].revision) record.upper.w=1;
    slot.created=slot.revision=++version;
    ++instanceVersion;
    slot.visibilityStamp=++worldVersion;
    visibilityVersion=slot.visibilityStamp;
    if (castsShadow(i)) ++shadowVersion;
    if (emits(i)) ++emissionVersion;
    // The sort key and the GPU batch are unchanged. The sorted packet
    // table is borrowed by picking, lighting and direct submissions.
    if (!topologyChanged)
        for (size_t j=0;j<slot.bindings.size();++j)
            packets[packetByPrimitive[slot.firstPacket+j]].hidden=!visible;
}

bool RenderScene::sampleMaterials(std::span<const MaterialPose> samples) {
    if (samples.size()!=properties.size()) throw std::invalid_argument("Wrong material pose count");
    auto destination=std::span(table).last(samples.size());
    bool changed=false,shadows=false,coverage=false;
    for (size_t i=0;i<samples.size();++i) {
        const auto& value=samples[i];
        const auto& prior=properties[i];
        if (value==prior) continue;
        const auto& layer=destination[i];
        if (!validProperties(value) || (!layer.animatedCutoff && value.cutoff!=prior.cutoff) ||
            value.transforms.size()!=prior.transforms.size())
            throw std::invalid_argument("Invalid material pose or changed layout");
        for (size_t j=0;j<value.transforms.size();++j)
            if (value.transforms[j].source!=prior.transforms[j].source)
                throw std::invalid_argument("Material pose cannot rebind UV streams");
        changed=true;
        coverage|=value.cutoff!=prior.cutoff;
        shadows|=layer.castShadow && (layer.animatedCutoff || layer.alphaCutoff>0);
    }
    if (!changed) return false;
    // The full batch is valid. Reuse fixed-size storage so no allocation
    // or partial publication is possible inside a frame.
    for (size_t i=0;i<samples.size();++i) {
        const auto& value=samples[i];
        auto& next=properties[i];
        next.factors=value.factors;
        next.emission=destination[i].emission=value.emission;
        next.cutoff=value.cutoff;
        if (destination[i].animatedCutoff)
            destination[i].alphaCutoff=destination[i].parameters.w=value.cutoff;
        std::ranges::copy(value.transforms,next.transforms.begin());
    }
    if (coverage && !topologyChanged)
        for (auto& draw:packets) draw.material.w=table[draw.materialIndex].parameters.w;
    ++materialVersion;
    visibilityVersion=++worldVersion;
    if (shadows) ++shadowVersion;
    return true;
}

void RenderScene::setMaterial(InstanceHandle handle, uint32_t primitive, uint32_t material) {
    require(handle);
    auto& binding = slots[handle.slot].bindings.at(primitive);
    if (binding == material) return;
    const auto& next = table.at(material);
    const auto& prior = table[binding];
    if (next.castShadow != prior.castShadow ||
        (next.castShadow && (next.needsCoverageTest() || prior.needsCoverageTest()))) ++shadowVersion;
    if (next.emissive || prior.emissive) ++emissionVersion;
    binding = material;
    ++topologyVersion;
    ++instanceVersion;
    ++worldVersion;
    topologyChanged = true;
}

std::span<const Draw> RenderScene::draws() {
    if (!topologyChanged) return packets;
    packets.clear();
    for (uint32_t i = 0; i < data.size(); ++i) {
        if (!data[i].identity.w) continue;
        const auto& mesh = meshes[data[i].identity.z];
        if (mesh.primitiveCount>UINT32_MAX-packets.size()) throw std::length_error("Scene packet limit");
        slots[i].firstPacket=uint32_t(packets.size());
        for (uint32_t j = 0; j < mesh.primitiveCount; ++j) {
            const auto material = slots[i].bindings[j];
            Draw packet{primitives[mesh.firstPrimitive + j].range};
            packet.primitiveIndex = mesh.firstPrimitive + j;
            packet.topology=primitives[packet.primitiveIndex].topology;
            packet.instanceSlot = i;
            packet.materialIndex = material;
            // Preserve the library address even when a streaming frame
            // remaps the GPU material table to a temporary detail slot.
            packet.material = table[material].parameters;
            packet.castShadow = packet.surface() && table[material].castShadow;
            packet.alphaBlend = table[material].alphaBlend;
            packet.masked = table[material].needsCoverageTest();
            packet.thinSheet = table[material].pairedLighting();
            packet.emissive = packet.surface() && table[material].emissive;
            packet.pane = table[material].pane;
            packet.decal = table[material].decal;
            packet.sourceAlpha = table[material].sourceAlpha;
            packet.transmission = table[material].transmission;
            packet.hidden = !data[i].visible();
            packets.push_back(packet);
        }
    }
    std::stable_sort(packets.begin(), packets.end(), [](const Draw& a, const Draw& b) {
        if (a.alphaBlend != b.alphaBlend) return !a.alphaBlend;
        if (a.materialIndex!=b.materialIndex) return a.materialIndex<b.materialIndex;
        return a.topology<b.topology;
    });
    // Invert the material sort once. Visibility changes then touch only
    // the primitives of the affected object, without resorting or allocating.
    packetByPrimitive.resize(packets.size());
    for (uint32_t i=0;i<packets.size();++i) {
        const auto& draw=packets[i];
        const auto slot=draw.instanceSlot;
        const auto local=draw.primitiveIndex-meshes[data[slot].identity.z].firstPrimitive;
        packetByPrimitive[slots[slot].firstPacket+local]=i;
    }
    topologyChanged = false;
    return packets;
}

void RenderScene::submitted() {
    submittedVersion = version;
    submittedWorld = worldVersion;
    submittedTopology = topologyVersion;
    overlayCount = 0;
    for (auto i : moving) {
        if (!slots[i].moved) continue;
        data[i].previous = data[i].world;
        slots[i].moved = false;
        slots[i].revision = ++version;
    }
    moving.clear();
}

} // namespace cosmic
