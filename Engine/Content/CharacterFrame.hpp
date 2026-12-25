#pragma once

#include <Animation/Rig.hpp>
#include <stdexcept>

namespace cosmic::content {

// A frozen transition includes all authored weights, property samples and
// local transforms. Both arrays are borrowed together.
struct FrozenMorphPose {
    const animation::Local* locals{};
    const float* weights{};
    uint32_t nodes{}, count{};
};
static_assert(sizeof(FrozenMorphPose)==24);

// Integer cursors cross the scripting boundary without reducing precision.
// The controller pins its optional arrays until its next update. Synchronous
// readers borrow them. A deferred reader must copy the complete snapshot.
struct CharacterFrame {
    static constexpr uint32_t firstLoop=1,secondLoop=2,morphSnapshot=4;
    uint64_t object{}, script{};
    uint64_t firstTick{}, secondTick{};
    uint32_t firstClip=animation::none, secondClip=animation::none, flags{};
    float mix{};
    // Local[frozenCount] for ordinary rigs, FrozenMorphPose with morphSnapshot.
    const void* frozen{};
    const animation::LocalEdit* edits{};
    uint32_t frozenCount{}, editCount{};
    animation::PoseLayers layers(const animation::Rig& rig) const {
        const auto weights=rig.scalarCount();
        if ((flags&~(firstLoop|secondLoop|morphSnapshot)) ||
            (frozenCount && frozenCount!=rig.nodes().size()) || editCount>rig.nodes().size() ||
            bool(frozenCount)!=bool(frozen) || bool(editCount)!=bool(edits) ||
            bool(flags&morphSnapshot)!=(frozenCount && weights))
            throw std::invalid_argument("Invalid animation flags or layer lengths");
        if (flags&morphSnapshot) {
            const auto& pose=*static_cast<const FrozenMorphPose*>(frozen);
            if (!pose.locals || !pose.weights || pose.nodes!=frozenCount || pose.count!=weights)
                throw std::invalid_argument("Invalid frozen morph pose");
            return {{pose.locals,pose.nodes},{edits,editCount},{pose.weights,pose.count}};
        }
        return {{static_cast<const animation::Local*>(frozen),frozenCount},{edits,editCount}};
    }
};
static_assert(sizeof(CharacterFrame)==72 && sizeof(animation::Local)==40 && sizeof(animation::LocalEdit)==44);
} // namespace cosmic::content
