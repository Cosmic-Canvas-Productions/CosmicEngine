#pragma once

#include "Character.hpp"
#include "Detail.h"

namespace cosmic::content::detail {
// A target only stores changed attributes. Sparse source data stays
// sparse, and positions share the source section's vertex indexing.
struct MorphDelta {
    uint32_t target{};
    std::vector<uint32_t> rows; // Empty for dense data.
    std::vector<float> values;
};
struct MorphAttribute {
    static constexpr uint32_t position=0,normal=1,tangent=2,color=3,uv=4;
    uint32_t channel{}; // UV channels follow the bound texture-coordinate layout.
    glm::vec2 offset{},scale{1};
    float rotation{};
    std::vector<float> base;
    std::vector<MorphDelta> deltas;
    uint32_t width() const noexcept { return channel>=uv ? 2 : channel==color ? 4 : 3; }
};
struct MorphSection {
    uint32_t vertices{},indices{};
    bool flat{};
    std::vector<MorphAttribute> attributes;
};
struct MorphCorner {
    static constexpr uint32_t end=0x80000000u;
    uint32_t vertex{},group{};
    uint32_t index() const noexcept { return vertex&~end; }
    bool last() const noexcept { return (vertex&end)!=0; }
};
static_assert(sizeof(MorphCorner)==8 && std::is_trivially_copyable_v<MorphCorner>);
struct MorphNormals {
    uint32_t groups{};
    std::vector<MorphCorner> corners;
};
struct MorphShape {
    scene::AssetId mesh{};
    uint32_t uvStride{};
    bool colors{}, tangents{};
    Digest targetNames{},sourceInputs{},geometry{},provenance{};
    std::vector<MorphSection> sections;
    MorphNormals normals;
};
constexpr uint64_t morphShapeCost=sizeof(MorphShape)+sizeof(MorphShapes::value_type);
struct MorphAccess {
    static const MorphShapes& shapes(const CharacterMotion& motion) { return motion.motionData->morphs; }
    static const MorphShape* find(const CharacterMotion& motion,scene::AssetId mesh) noexcept;
};
void validateMorphs(const animation::Rig& rig,std::span<const CharacterPart> parts,const MorphShapes& morphs,
                    std::stop_token stop);
void validateMorphMesh(const MorphShape& shape,const Mesh& mesh,std::stop_token stop);
Digest morphIdentity(const MorphShape& shape,std::span<const float> rest,std::stop_token stop,
                     std::span<const uint32_t> targetOrder);
Digest ambiguousMorphTargets(const MorphShape& shape,std::stop_token stop);
Digest morphGeometry(const Geometry& data,std::stop_token stop);
MorphNormals readMorphNormals(Bytes payload,std::span<const uint32_t> remap,std::stop_token stop);
void validateMorphNormals(const MorphNormals& groups,size_t vertices,uint64_t indices,std::stop_token stop);
void validateMorphTopology(const MorphNormals& groups,const Geometry& data,std::stop_token stop);
void generateMorphNormals(const MorphNormals& groups,std::span<Vertex> vertices,
                          std::span<glm::dvec3> scratch,std::stop_token stop);
void projectMorph(const MorphShape& shape,std::span<const float> local,MorphStreams result,
                  std::span<glm::vec3> positions,std::stop_token stop);

struct SkinDecode {
    struct Part {
        CharacterPart binding;
        std::vector<uint32_t> joints;
        uint32_t rigid=animation::none;
        uint32_t morphCount{};
        // The rig owns the mapped slots from decodeMotion through compile.
        std::span<const uint32_t> targetOrder;
        bool namedTargets{};
    };
    uint64_t limit{}, used{};
    uint32_t jointCount{}, morphCount{};
    uint64_t shapeBytes{};
    Digest targetNames{};
    std::span<const uint32_t> targetOrder;
    bool namedTargets{};
    MorphShapes shapes;
    InfluenceTable influences;
    std::vector<Part> parts;
    scene::AssetId firstMesh{};
    // Camera and light components are sampled from the same node table
    // as the actor whose pose they follow. Source order is stable.
    struct Component {
        uint32_t source;
        scene::AssetId owner;
        int32_t offset{};
        uint32_t track=animation::none;
    };
    std::vector<Component> components;
    std::vector<CharacterTrack> tracks;

    void allocateTracks(Source& source) {
        if (tracks.empty()) return;
        require(source.meshes.size()<=UINT64_MAX-firstMesh,"Insufficient controller ID range");
        auto& actor=*source.actor;
        actor.firstTrack=firstMesh+source.meshes.size();
        actor.tracks=uint32_t(tracks.size());
        assignTracks(actor);
    }
    void assignTracks(const Source::Actor& actor) {
        require(actor.tracks==tracks.size() && (!actor.tracks ||
                (actor.firstTrack && actor.tracks-1<=UINT64_MAX-actor.firstTrack)),
                "Missing or inconsistent animated transform tracks");
        for (size_t i=0;i<tracks.size();++i) tracks[i].id=actor.firstTrack+i;
        for (auto& item:components) if (item.track!=animation::none)
            item.owner=tracks.at(item.track).id;
    }

    void charge(uint64_t bytes) {
        require(bytes<=limit-used,"Character motion budget exceeded");
        used+=bytes;
    }

    // Merge a decoded mesh into actor order. Rigid attachments and
    // four-weight meshes added before or after a wide mesh have empty tails.
    void append(Part& part,SkinDecode&& body,size_t count) {
        if (part.morphCount) {
            require(body.shapes.size()==1 && body.shapes.front()->mesh==part.binding.mesh,
                    "Missing animated morph target data");
            charge(body.shapeBytes);
            shapes.push_back(std::move(body.shapes.front()));
        }
        auto& decoded=body.influences;
        const auto first=influences.rows.size();
        require(count && count<=UINT32_MAX-first,"Too many character vertices");
        charge(count*sizeof(Influence));
        part.binding.firstVertex=uint32_t(first);
        part.binding.vertices=uint32_t(count);
        if (!decoded.ordered.empty() || !influences.ordered.empty()) {
            require(decoded.ordered.empty() || part.rigid==animation::none,"Unexpected rigid ordered skin");
            charge((influences.ordered.empty() ? first+count : count)*sizeof(OrderedSkin));
            charge(decoded.rawWeights.size()*sizeof(double));
            influences.appendOrdered(decoded,count,0,part.joints);
        }
        if (!decoded.dual.empty() || !influences.dual.empty()) {
            require(decoded.dual.empty() || (part.rigid==animation::none && decoded.dual.size()==count),
                    "Invalid dual quaternion vertex count");
            charge((influences.dual.empty() ? first+count : count)*sizeof(float));
            if (!first) influences.dual=std::move(decoded.dual);
            else {
                if (influences.dual.empty()) influences.dual.resize(first);
                if (decoded.dual.empty()) influences.dual.resize(first+count);
                else influences.dual.insert(influences.dual.end(),decoded.dual.begin(),decoded.dual.end());
            }
        }
        if (!decoded.ends.empty() || !influences.ends.empty()) {
            charge((influences.ends.empty() ? first+count : count)*sizeof(uint32_t));
            charge(decoded.extra.size()*sizeof(JointWeight));
            require(decoded.extra.size()<=UINT32_MAX-influences.extra.size(),"Too many skin influences");
            if (influences.ends.empty()) influences.ends.resize(first);
            const auto prior=uint32_t(influences.extra.size());
            if (decoded.ends.empty()) influences.ends.resize(first+count,prior);
            else {
                for (auto& w:decoded.extra) w.joint=part.joints[w.joint];
                if (!first) {
                    influences.extra=std::move(decoded.extra);
                    influences.ends=std::move(decoded.ends);
                } else {
                    for (auto end:decoded.ends) influences.ends.push_back(prior+end);
                    influences.extra.insert(influences.extra.end(),decoded.extra.begin(),decoded.extra.end());
                }
            }
        }
        if (part.rigid!=animation::none) {
            Influence attached;
            attached.joints.x=part.rigid;
            attached.weights.x=1;
            influences.rows.insert(influences.rows.end(),count,attached);
        } else {
            require(decoded.rows.size()==count,"Wrong number of character influences");
            for (auto& row:decoded.rows)
                for (int lane=0;lane<4;++lane) row.joints[lane]=part.joints[row.joints[lane]];
            if (!first) influences.rows=std::move(decoded.rows);
            else influences.rows.insert(influences.rows.end(),decoded.rows.begin(),decoded.rows.end());
        }
    }
};
struct Gltf;
inline bool hasTransformCurves(const animation::Rig& rig) {
    for (const auto& clip:rig.clips())
        for (const auto& channel:clip.channels)
            if (channel.interpolation==animation::Interpolation::TransformCurves) return true;
    return false;
}
std::vector<uint32_t> rigIndices(const cgltf_data& data,SkinDecode& skin,
                                 std::span<const uint8_t> active,uint32_t& nodeCount);
void selectParts(const Gltf& gltf,std::span<const uint8_t> active,const CharacterOptions& options,
                 SkinDecode& skin,std::stop_token stop);
animation::Rig decodeMotion(Gltf& gltf,const Source& source,SkinDecode& skin,std::span<const uint8_t> active,std::stop_token stop);
// A staged append may already own the accepted rig. Decode every new
// source against the allowance still free after all earlier contributions.
inline uint64_t remainingMotion(const Builder& output) {
    const auto accepted=output.motion ? output.motion->motionBytes() : 0;
    require(accepted<=output.motionLimit && output.motionReserved<=output.motionLimit-accepted,
            "Character motion budget exceeded");
    return output.motionLimit-accepted-output.motionReserved;
}
void appendMotion(Builder& output,SkinDecode&& skin,animation::Rig&& rig);
void finishMotion(Builder& output);
} // namespace cosmic::content::detail
