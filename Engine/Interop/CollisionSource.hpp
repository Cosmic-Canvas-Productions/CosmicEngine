#pragma once

#include "Runtime.h"
#include <Core/BodyRules.hpp>
#include <Content/Character.hpp>
#include <Scene/Session.hpp>

#include <cmath>
#include <optional>
#include <vector>

namespace cosmic::managed {

// Authoring only. Baking an indexed surface copies the referenced positions
// into the proposed rigid frame, including all parent transforms. The saved
// collider then has no dependency on a render library or animation player.
inline void collisionGeometry(const scene::Session& session,scene::Entity root,bool descendants,
                              const content::Library& assets,const content::CharacterMotion* motion,
                              const glm::mat4& frame,animation::Time sample,CosmicCollisionStream& output) {
    static_assert(sizeof(CosmicCollisionRange)==24 && sizeof(CosmicCollisionStream)==56);
    if (const char* problem=scene::BodyComponent::rootIssue({1,0,frame})) throw std::invalid_argument(problem);
    const bool copy=output.vertices || output.indices || output.ranges;
    if (copy && !(output.vertices && output.indices && output.ranges))
        throw std::invalid_argument("Provide all three collision geometry buffers");
    const bool animated=sample.clip!=animation::none;
    if (!std::isfinite(sample.seconds) || sample.seconds<0 || (!animated && sample.seconds!=0) ||
        (animated && (!motion || sample.clip>=motion->rig().clips().size())))
        throw std::invalid_argument("Invalid collision pose sample");

    const auto& graph=session.world();
    const auto& objects=session.document().objects;
    const auto visibility=session.visibilityFlags();
    const auto transforms=graph.matrices();
    const auto inverse=glm::inverse(glm::dmat4(frame));
    std::optional<animation::Pose> pose;
    std::vector<uint32_t> remap;
    std::vector<glm::vec3> morphed;
    uint32_t vertices=0,indices=0,meshes=0,visited=0;
    const auto visit=[&](uint32_t slot) {
        ++visited;
        const auto& object=objects[slot];
        if (!object.mesh || (!visibility.empty() && visibility[slot])) return;
        const auto id=object.mesh->asset;
        const auto* asset=assets.mesh(id);
        if (!asset || !asset->data) throw std::invalid_argument("Missing source geometry for a selected mesh");
        const auto& data=*asset->data;
        const auto count=3*data.triangleCount();
        if (!count) return; // A screen-space point or segment has no collision surface.
        if (count>body::maxIndices-indices)
            throw std::length_error("Collision uses over 1048576 triangles. Split this branch into smaller colliders");
        if (copy && (meshes>=output.capacityRanges || indices+count>output.capacityIndices))
            throw std::length_error("Insufficient collision range or triangle buffer");
        auto matrix=inverse*glm::dmat4(transforms[slot]);
        const auto* part=motion ? motion->part(id) : nullptr;
        if (copy && part && !pose) {
            pose.emplace(motion->rig());
            if (animated) pose->sample(sample);
        }
        if (copy) {
            if (const auto* placement=object.mesh->attributes.pose()) {
                if (!part) throw std::invalid_argument("Missing animated instance collision binding");
                matrix*=glm::dmat4(placement->transform(pose->models()[part->rigNode]));
            }
        }
        const bool mirrored=glm::determinant(glm::dmat3(matrix))<0;
        morphed.clear();
        if (copy && animated && part && motion->hasMorphs(id)) {
            morphed.resize(data.vertices.size());
            motion->morphPositions(*asset,pose->weights(),morphed);
        }
        const auto base=vertices,first=indices;
        remap.assign(data.vertices.size(),UINT32_MAX);
        for (size_t section=0;section<data.sections.size();++section) {
            if (data.topology(section)!=MeshTopology::Triangles) continue;
            const auto range=data.sections[section];
            for (auto index:std::span(data.indices).subspan(range.firstIndex,range.indexCount)) {
                if (index>=remap.size()) throw std::invalid_argument("Mesh index out of range");
                auto& target=remap[index];
                if (target==UINT32_MAX) {
                    if (vertices==body::maxVertices)
                        throw std::length_error("Collision uses over 1048576 vertices. Split this branch into smaller colliders");
                    target=vertices++;
                    if (copy) {
                        if (target>=output.capacityVertices) throw std::length_error("Insufficient collision vertex buffer");
                        auto point=morphed.empty() ? data.vertices[index].position : morphed[index];
                        if (part)
                            point=motion->skinPosition(part->firstVertex+index,pose->palette(),point,pose->jointBases(),pose->jointOrigins());
                        const auto p=glm::vec3(matrix*glm::dvec4(point,1));
                        const CosmicVector3 local{p.x,p.y,p.z};
                        if (!body::bounded(local,body::maxPosition))
                            throw std::invalid_argument("Collision point outside the local coordinate range");
                        output.vertices[target]=local;
                    }
                }
                if (copy) output.indices[indices]=target;
                ++indices;
            }
        }
        if (copy) {
            if (mirrored)
                for (uint32_t i=first;i<indices;i+=3) std::swap(output.indices[i+1],output.indices[i+2]);
            output.ranges[meshes]={object.transform.id,base,vertices-base,first,indices-first};
        }
        ++meshes;
    };
    if (descendants) graph.visitSubtree(root,visit);
    else visit(root.slot);
    output.verticesWritten=vertices;
    output.indicesWritten=indices;
    output.rangesWritten=meshes;
    output.objects=visited;
}

} // namespace cosmic::managed
