#pragma once

#include "Character.hpp"
#include "Detail.h"

namespace cosmic::content::detail {

inline void validateAssociates(const animation::Rig& rig,const InfluenceTable& table,std::stop_token stop) {
    if (table.associates.empty()) return;
    const auto joints=rig.joints();
    require(table.ordered.size()==table.rows.size() && table.associates.size()<joints.size(),
            "Invalid associate frame table");
    const auto identity=[&](uint32_t slot) {
        return slot<joints.size() && !rig.sourceOrigins().bind(slot) && joints[slot].inverseBind==glm::mat4(1.) &&
               (rig.inverseBindBases().empty() || rig.inverseBindBases()[slot]==glm::dmat3(1.));
    };
    std::vector<uint8_t> linked(joints.size());
    uint32_t minimum{};
    for (const auto& frame:table.associates) {
        require(frame.joint>=minimum && frame.joint!=frame.reference &&
                identity(frame.joint) && identity(frame.reference),
                "Invalid associate joint or reference");
        minimum=frame.joint+1;
        linked[frame.joint]=1;
        for (int c=0;c<4;++c) for (int r=0;r<3;++r)
            require(std::isfinite(frame.left[c][r]) && std::isfinite(frame.right[c][r]),
                    "Non-finite associate bind frame");
    }
    for (const auto& frame:table.associates)
        require(!linked[frame.reference],"An associate reference cannot be another relative link");
    // Disallow a relative joint in an ordinary skin or as a mesh frame.
    for (size_t i=0;i<table.rows.size();++i) {
        if (!(i&65535)) checkStop(stop);
        const auto& op=table.ordered[i];
        if (op.count) require(!linked.at(op.frame),"Relative link used as mesh frame");
        if (op.mode==OrderedSkin::Mode::Additive) continue;
        const auto& row=table.rows[i];
        for (int j=0;j<4;++j)
            require(!row.weights[j] || !linked.at(row.joints[j]),"Relative link in an ordinary skin");
        for (const auto& weight:table.additional(i))
            require(!linked.at(weight.joint),"Relative link in an ordinary skin");
    }
}

// A row must refer to the mesh placement, never a plausible unrelated
// joint in the same rig. A repeated bone/bind pair can have a private
// identity child for glTF palette uniqueness. That child may not move.
inline void validateOrderedFrames(const animation::Rig& rig,std::span<const CharacterPart> parts,
                                  const InfluenceTable& table,std::stop_token stop) {
    validateAssociates(rig,table,stop);
    if (table.ordered.empty()) return;
    std::vector<uint8_t> changesFrame(rig.nodes().size());
    for (const auto& clip:rig.clips()) for (const auto& channel:clip.channels)
        if (channel.property<=animation::Property::Scale) changesFrame[channel.node]=1;
    for (const auto& parameter:rig.parameters())
        if (parameter.target==animation::TargetProperty::MatrixTranslation) changesFrame[parameter.node]=1;
    for (const auto& origin:rig.sourceOrigins().nodes) changesFrame[origin.slot]=1;
    for (const auto& rest:rig.restBases())
        if (rest.scale!=glm::dvec3(1) || rest.rotation!=glm::dvec4(0,0,0,1)) changesFrame[rest.node]=1;
    for (const auto& part:parts) {
        uint32_t frame=animation::none;
        for (uint32_t i=0;i<part.vertices;++i) {
            if (!(i&65535)) checkStop(stop);
            const auto& op=table.ordered[part.firstVertex+i];
            if (!op.count) continue;
            if (frame==animation::none) frame=op.frame;
            require(op.frame==frame,"Inconsistent ordered skin mesh frames");
        }
        if (frame==animation::none) continue;
        require(frame<rig.joints().size(),"Ordered mesh frame is outside the joint palette");
        const auto& joint=rig.joints()[frame];
        require(!rig.sourceOrigins().bind(frame) && joint.inverseBind==glm::mat4(1.) &&
                (rig.inverseBindBases().empty() || rig.inverseBindBases()[frame]==glm::dmat3(1.)),
                "Ordered mesh frame requires an identity bind");
        if (joint.node==part.rigNode) continue;
        const auto& node=rig.nodes()[joint.node];
        const bool identity=node.matrix ? *node.matrix==glm::mat4(1.) :
            node.rest.translation==glm::vec3(0) && node.rest.rotation==glm::vec4(0,0,0,1) &&
            node.rest.scale==glm::vec3(1);
        require(node.parent==part.rigNode && !changesFrame[joint.node] && identity,
                "Ordered skin references the wrong mesh frame");
    }
}
} // namespace cosmic::content::detail
