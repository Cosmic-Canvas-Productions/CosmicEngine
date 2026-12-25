#include "RenderScene.hpp"

#include <Core/WorkBatch.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <stdexcept>

namespace cosmic {
namespace {

template<class T>
bool overlaps(std::span<const T> input,std::span<const T> output) {
    if (input.empty() || output.empty()) return false;
    const std::less<const T*> less;
    return less(input.data(),output.data()+output.size()) && less(output.data(),input.data()+input.size());
}

// Most poses borrow the controller's preallocated output directly. A
// caller may also exchange two live sections (including sparse colors,
// tangents and UVs) in one batch. Snapshot only such aliased inputs.
struct MorphEdit {
    PoseUpdate::Morph input;
    const DeformationLayout::MorphRange* range{};
    DeformationLayout::Attributes* target{};
    std::vector<Vertex> savedVertices;
    DeformationLayout::Attributes saved;

    void clear() noexcept {
        input={};
        range=nullptr;
        target=nullptr;
    }

    bool prepare(const DeformationLayout::Section& part,const PoseUpdate& edit,
                 const DeformationLayout& shapes,std::span<const Vertex> posed,
                 DeformationLayout::Attributes& attributes) {
        range=&*part.morph;
        target=&attributes;
        const auto current=range->read(attributes,part.vertexCount);
        if (const auto* stream=std::get_if<PoseUpdate::Morph>(&edit.data)) input=*stream;
        else if (std::holds_alternative<std::monostate>(edit.data))
            input={shapes.rest(part.primitive),range->read(shapes.restAttributes(),part.vertexCount)};
        else throw std::invalid_argument("Expected a complete morph pose");

        auto& next=input.attributes;
        if (input.vertices.size()!=part.vertexCount || next.tangents.size()!=current.tangents.size() ||
            next.colors.size()!=current.colors.size() || next.additionalUV.size()!=current.additionalUV.size())
            throw std::invalid_argument("Wrong morph stream lengths");
        next.validate(part.vertexCount);
        const auto save=[](auto& values,auto& copy) {
            copy.assign(values.begin(),values.end());
            values=copy;
        };
        if (overlaps<Vertex>(input.vertices,posed)) save(input.vertices,savedVertices);
        for (auto stream:{std::span(attributes.tangents),std::span(attributes.colors)}) {
            if (overlaps<glm::vec4>(next.tangents,stream)) save(next.tangents,saved.tangents);
            if (overlaps<glm::vec4>(next.colors,stream)) save(next.colors,saved.colors);
        }
        if (overlaps<glm::vec2>(next.additionalUV,attributes.additionalUV)) save(next.additionalUV,saved.additionalUV);
        return !std::ranges::equal(current.tangents,next.tangents) ||
               !std::ranges::equal(current.colors,next.colors) ||
               !std::ranges::equal(current.additionalUV,next.additionalUV);
    }
};

// Holds borrowed input until the whole batch has passed validation. A
// palette borrowed from this scene is snapshotted if it will be copied,
// so two sections may swap their poses in the same submission.
struct PreparedPose {
    std::span<const Vertex> bind;
    std::span<Vertex> vertices;
    std::span<const DeformedVertex> nextVertices;
    std::span<SkinTransform> current;
    std::span<const SkinTransform> nextJoints;
    std::vector<SkinTransform> saved;
    std::span<glm::dmat3> currentBases;
    std::span<const glm::dmat3> nextBases;
    std::vector<glm::dmat3> savedBases;
    std::unique_ptr<MorphEdit> morph;
    Bounds local{};
    double travel{};
    bool changed{}, paletteEdit{}, appearance{}, reflected{};

    void clear() noexcept {
        bind={};
        vertices={};
        nextVertices={};
        current={};
        nextJoints={};
        saved.clear();
        currentBases={};
        nextBases={};
        savedBases.clear();
        if (morph) morph->clear();
        travel=0;
        changed=paletteEdit=appearance=false;
    }

    DeformedVertex point(size_t i) const {
        if (nextVertices.empty()) return {bind[i].position,bind[i].normal};
        return nextVertices[i];
    }

    void measureJoints(const DeformationLayout::Section& part, const PoseUpdate& edit,
                       std::span<SkinTransform> palette,std::span<glm::dmat3> orientation) {
        const auto& skin = part.skin;
        current = palette.subspan(skin.firstJoint,skin.jointCount);
        if (!skin.dual.empty()) currentBases=orientation.subspan(skin.firstJoint,skin.jointCount);
        if (auto* oriented=std::get_if<PoseUpdate::OrientedJoints>(&edit.data)) {
            if (currentBases.empty() || oriented->bases.size()!=skin.jointCount ||
                oriented->transforms.size()!=skin.jointCount)
                throw std::invalid_argument("Wrong dual quaternion palette size");
            nextJoints=oriented->transforms;
            nextBases=oriented->bases;
        } else if (auto* joints = std::get_if<PoseUpdate::Joints>(&edit.data)) {
            if (joints->size() != skin.jointCount) throw std::invalid_argument("Wrong skin palette size");
            nextJoints = *joints;
        } else if (std::holds_alternative<std::monostate>(edit.data)) {
            saved.resize(skin.jointCount);
            nextJoints = saved;
        } else throw std::invalid_argument("Expected a joint palette");
        if (!currentBases.empty() && nextBases.empty()) {
            savedBases.reserve(nextJoints.size());
            for (const auto& m:nextJoints)
                savedBases.push_back(glm::transpose(glm::dmat3(glm::dvec3(m.x),glm::dvec3(m.y),glm::dvec3(m.z))));
            nextBases=savedBases;
        }
        if (std::ranges::equal(current,nextJoints) && std::ranges::equal(currentBases,nextBases)) return;
        const auto measured = skin.measure(current,nextJoints,currentBases,nextBases);
        local = measured.bounds;
        travel = measured.travel;
        // Validate every authored transform above, including the ones
        // without influences. Only supported joints can move a vertex.
        paletteEdit=true;
        changed=skin.supports.size()==skin.jointCount || std::ranges::any_of(skin.supports,[&](const auto& support) {
            return current[support.joint]!=nextJoints[support.joint] ||
                   (!nextBases.empty() && currentBases[support.joint]!=nextBases[support.joint]);
        });
        if (changed && std::ranges::all_of(skin.supports,[&](const auto& support) {
                return nextJoints[support.joint]==SkinTransform{} &&
                       (nextBases.empty() || nextBases[support.joint]==glm::dmat3(1));
            }))
            local = part.bounds;
        if (overlaps<glm::dmat3>(nextBases,orientation)) {
            savedBases.assign(nextBases.begin(),nextBases.end());
            nextBases=savedBases;
        }
        if (overlaps<SkinTransform>(nextJoints,palette)) {
            saved.assign(nextJoints.begin(),nextJoints.end());
            nextJoints = saved;
        }
    }

    void measureVertices(const DeformationLayout::Section& part, const PoseUpdate& edit,
                         const DeformationLayout& shapes, std::span<Vertex> posed,
                         DeformationLayout::Attributes& attributes) {
        const auto start = part.firstVertex-shapes.firstVertex();
        vertices = posed.subspan(start,part.vertexCount);
        if (part.morph) {
            if (!morph) morph=std::make_unique<MorphEdit>();
            appearance=morph->prepare(part,edit,shapes,posed,attributes);
            bind=morph->input.vertices;
        } else if (auto* stream = std::get_if<PoseUpdate::Vertices>(&edit.data)) {
            if (stream->size() != part.vertexCount) throw std::invalid_argument("Wrong posed vertex count");
            nextVertices = *stream;
        } else if (std::holds_alternative<std::monostate>(edit.data)) {
            bind = shapes.rest().subspan(start,part.vertexCount);
        } else throw std::invalid_argument("Primitive has no skin");

        double displacement = 0;
        float turning = 0;
        local = {point(0).position,point(0).position};
        for (size_t j = 0; j < vertices.size(); ++j) {
            const auto v = point(j);
            if (part.morph) {
                const auto& full=bind[j];
                if (!std::isfinite(full.uv.x) || !std::isfinite(full.uv.y) ||
                    !std::isfinite(full.uv1.x) || !std::isfinite(full.uv1.y))
                    throw std::invalid_argument("Invalid posed texture coordinates");
                appearance|=vertices[j].uv!=full.uv || vertices[j].uv1!=full.uv1;
            }
            const auto length = glm::dot(v.normal,v.normal);
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z) ||
                !(length > 1e-12f) || !std::isfinite(length))
                throw std::invalid_argument("Invalid posed position or normal");
            local.lower = glm::min(local.lower,v.position);
            local.upper = glm::max(local.upper,v.position);
            // Local displacements are scaled into metres only during
            // surface refresh. Squaring either extreme can lose a float.
            const auto dp = glm::dvec3(vertices[j].position)-glm::dvec3(v.position);
            const auto dn = vertices[j].normal-v.normal;
            displacement = std::max(displacement,glm::dot(dp,dp));
            turning = std::max(turning,glm::dot(dn,dn));
            changed |= vertices[j].position != v.position || vertices[j].normal != v.normal;
        }
        if (!std::isfinite(displacement) || !std::isfinite(turning))
            throw std::invalid_argument("Excessive shape displacement");
        if (std::holds_alternative<std::monostate>(edit.data)) local = part.bounds;
        else if (part.morph && !part.morph->dense) {
            // A legal accessor may have unused rows between the referenced
            // vertices. Match indexed CPU bounds even if those rows move.
            local={bind.front().position,bind.front().position};
            for (auto index:part.indices) {
                const auto p=bind[index-part.firstVertex].position;
                local.lower=glm::min(local.lower,p);
                local.upper=glm::max(local.upper,p);
            }
        }
        changed|=appearance;
        // A rotating shading frame also shortens the useful history.
        travel = std::sqrt(displacement)+0.1*std::sqrt(turning);
    }

    void publish() const noexcept {
        if (!current.empty()) {
            if (!paletteEdit) return;
            std::memcpy(current.data(),nextJoints.data(),nextJoints.size_bytes());
            if (!nextBases.empty()) std::memcpy(currentBases.data(),nextBases.data(),nextBases.size_bytes());
            return;
        }
        if (morph && morph->range) {
            std::ranges::copy(morph->input.vertices,vertices.begin());
            morph->range->write(*morph->target,morph->input.attributes);
            return;
        }
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto v = point(i);
            vertices[i].position = v.position;
            vertices[i].normal = v.normal;
        }
    }
};
struct MeshPose {
    Bounds bounds;
    double travel{};
    bool changed{}, appearance{}, reflected{};
    std::optional<Bounds> deformable;
};
struct InstancePose { uint32_t slot; glm::vec4 lower, upper; bool overlay{}; };
} // namespace

struct PoseWorkspace::Data {
    std::vector<PreparedPose> prepared;
    std::vector<const PreparedPose*> affected;
    std::vector<MeshPose> pending;
    std::vector<InstancePose> updates;
};

PoseWorkspace::PoseWorkspace() : data(std::make_unique<Data>()) {}
PoseWorkspace::~PoseWorkspace() = default;

void RenderScene::setDeformation(uint32_t primitive, std::span<const DeformedVertex> vertices) {
    const PoseUpdate edit{primitive,vertices};
    setPose({&edit,1});
}

void RenderScene::setSkin(uint32_t primitive, std::span<const SkinTransform> transforms) {
    const PoseUpdate edit{primitive,transforms};
    setPose({&edit,1});
}

void RenderScene::resetDeformation(uint32_t primitive) {
    const PoseUpdate edit{primitive};
    setPose({&edit,1});
}

void RenderScene::setPose(std::span<const PoseUpdate> edits, WorkBatch* workers) {
    PoseWorkspace::Data temporary;
    submitPose(edits,temporary,workers);
}

void RenderScene::setPose(std::span<const PoseUpdate> edits, PoseWorkspace& storage, WorkBatch* workers) {
    submitPose(edits,*storage.data,workers);
}

void RenderScene::submitPose(std::span<const PoseUpdate> edits, PoseWorkspace::Data& storage, WorkBatch* workers) {
    if (edits.empty()) return;
    if (!shapes || edits.size() > shapes->sections().size())
        throw std::invalid_argument("Invalid pose batch");
    auto& [scratch,affected,pending,updates]=storage;
    if (scratch.size()<edits.size()) scratch.resize(edits.size());
    const auto prepared=std::span(scratch).first(edits.size());
    // Drop borrowed spans on every exit, including a failed worker.
    struct Release {
        std::span<PreparedPose> items;
        ~Release() { for (auto& item:items) item.clear(); }
    } release{prepared};
    affected.assign(primitives.size(),nullptr);
    for (size_t i = 0; i < edits.size(); ++i) {
        const auto id = edits[i].primitive;
        if (id >= affected.size() || affected[id] || !shapes->section(id))
            throw std::invalid_argument("Missing or repeated deformation section");
        affected[id] = &prepared[i];
    }
    auto measure = [&](size_t i) {
        const auto& part = *shapes->section(edits[i].primitive);
        if (part.skin) prepared[i].measureJoints(part,edits[i],palette,orientation);
        else prepared[i].measureVertices(part,edits[i],*shapes,posed,attributes);
        auto& next=prepared[i];
        next.reflected=edits[i].reflected;
        // A reflection perpendicular to a flat sheet can change its front
        // without moving any vertex. Invalidate visibility and cache history.
        if (next.reflected!=sectionState[part.primitive].reflected) {
            if (!next.changed) next.local=primitives[part.primitive].bounds;
            next.changed=next.appearance=true;
        }
    };
    if (workers) workers->run(edits.size(),measure);
    else for (size_t i = 0; i < edits.size(); ++i) measure(i);
    if (std::ranges::none_of(prepared,&PreparedPose::changed)) {
        if (std::ranges::any_of(prepared,&PreparedPose::paletteEdit)) {
            for (const auto& edit : prepared) if (edit.paletteEdit) edit.publish();
            ++version;
        }
        return;
    }
    for (size_t i = 0; i < edits.size(); ++i)
        if (!prepared[i].changed) affected[edits[i].primitive] = nullptr;

    // Evaluate each mesh once, including invisible meshes and meshes that
    // share primitive ranges. Validate the final envelope of every instance
    // before changing a single vertex, palette, revision or public bound.
    pending.clear();
    pending.resize(meshes.size());
    for (size_t i = 0; i < meshes.size(); ++i) {
        const auto& mesh = meshes[i];
        auto& next = pending[i];
        for (uint32_t j = 0; j < mesh.primitiveCount; ++j) {
            const auto id = mesh.firstPrimitive+j;
            const auto* change = affected[id];
            const bool reflected=change ? change->reflected : sectionState[id].reflected;
            if (j && reflected!=next.reflected)
                throw std::invalid_argument("Inconsistent local winding across mesh sections");
            next.reflected=reflected;
            if (change) {
                next.changed = true;
                next.appearance |= change->appearance;
                next.travel += change->travel;
            }
            const auto& b = change ? change->local : primitives[id].bounds;
            // Cover every movable section, including ones unchanged in
            // this edit. A lighting cache can miss multiple pose updates.
            if (mesh.primitiveCount > 1 && shapes->section(id)) {
                if (!next.deformable) next.deformable = b;
                else {
                    next.deformable->lower = glm::min(next.deformable->lower,b.lower);
                    next.deformable->upper = glm::max(next.deformable->upper,b.upper);
                }
            }
            if (j == 0) next.bounds = b;
            else {
                next.bounds.lower = glm::min(next.bounds.lower,b.lower);
                next.bounds.upper = glm::max(next.bounds.upper,b.upper);
            }
        }
    }
    updates.clear();
    bool visible = false, shadow = false, light = false;
    for (uint32_t i = 0; i < data.size(); ++i) {
        const auto mesh = data[i].identity.z;
        if (!data[i].identity.w || !pending[mesh].changed) continue;
        const auto next = transformInstance(data[i].world,pending[mesh].bounds);
        updates.push_back({i,next.lower,next.upper});
        if (pending[mesh].reflected) updates.back().lower.w=-1;
        // Keep parked bounds ready for culling on reveal. No hidden
        // instance can currently cast a shadow or emit into the scene.
        if (!data[i].visible()) continue;
        visible = true;
        for (uint32_t j = 0; j < meshes[mesh].primitiveCount; ++j) {
            if (!affected[meshes[mesh].firstPrimitive+j]) continue;
            const auto& material = table[slots[i].bindings[j]];
            shadow |= material.castShadow;
            light |= material.emissive;
            updates.back().overlay |= material.alphaBlend;
        }
    }

    ++version;
    if (visible) {
        ++worldVersion;
        ++visibleDeformationVersion;
    }
    ++deformationVersion;
    if (shadow) ++shadowVersion;
    if (light) ++emissionVersion;
    for (size_t i = 0; i < edits.size(); ++i) {
        const auto& change = prepared[i];
        if (change.changed || change.paletteEdit) change.publish();
        if (!change.changed) continue;
        const auto id = edits[i].primitive;
        primitiveMotion[id] = deformationVersion;
        primitives[id].bounds = change.local;
        sectionState[id].reflected=change.reflected;
        if (!change.current.empty() && !sectionState[id].pendingSkin) {
            sectionState[id].pendingSkin=true;
            ++pendingSkins;
        }
    }
    for (size_t i = 0; i < meshes.size(); ++i) {
        if (!pending[i].changed) continue;
        meshes[i].bounds = pending[i].bounds;
        meshMotion[i].revision = deformationVersion;
        if (pending[i].appearance) meshMotion[i].appearanceRevision=deformationVersion;
        meshMotion[i].travel += pending[i].travel;
        meshMotion[i].deformable = pending[i].deformable;
    }
    for (const auto& update : updates) {
        if (update.overlay) includeOverlay(data[update.slot]);
        data[update.slot].lower = update.lower;
        data[update.slot].upper = update.upper;
        if (update.overlay) includeOverlay(data[update.slot]);
        // A pose before the first visible submission is its own history.
        // A later pose clears this override. Rigid motion still uses the
        // previous instance transform even while local vertices are held.
        if (slots[update.slot].created > submittedVersion) data[update.slot].upper.w = 1;
        slots[update.slot].revision = version;
    }
}

} // namespace cosmic
