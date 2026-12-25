#pragma once

#include "Character.hpp"
#include <algorithm>
#include <functional>
#include <stdexcept>

namespace cosmic::content::detail {

// A placement stores the node relative to its mesh or controller because
// a source can move in the combined rig. Use the same lookup for the live
// pose and the editor's rest pose. A link may never cross a source boundary.
template<class Ranges,class Key=std::identity>
uint32_t attachmentNode(const scene::ActorNode& link,const animation::Rig& rig,
                        std::span<const CharacterPart> parts,std::span<const CharacterTrack> tracks,
                        const Ranges& sources,Key key={}) {
    uint32_t reference{};
    if (link.kind==scene::ActorNode::Kind::Track) {
        const auto anchor=std::ranges::lower_bound(tracks,link.asset,{},&CharacterTrack::id);
        if (anchor==tracks.end() || anchor->id!=link.asset)
            throw std::invalid_argument("Missing transform controller");
        reference=anchor->rigNode;
    } else {
        const auto part=std::ranges::lower_bound(parts,link.asset,{},&CharacterPart::mesh);
        if (link.controller() || part==parts.end() || part->mesh!=link.asset)
            throw std::invalid_argument("Missing actor attachment owner");
        reference=part->rigNode;
    }
    const auto node=int64_t(reference)+link.offset;
    const auto source=std::ranges::upper_bound(sources,reference,{},key);
    if (node<0 || uint64_t(node)>=rig.nodes().size() ||
        std::ranges::upper_bound(sources,uint32_t(node),{},key)!=source ||
        (sources.size()>1 && uint64_t(node)+1==std::invoke(key,sources[1])))
        throw std::invalid_argument("Attachment refers to a node outside its source rig");
    return uint32_t(node);
}

} // namespace cosmic::content::detail
