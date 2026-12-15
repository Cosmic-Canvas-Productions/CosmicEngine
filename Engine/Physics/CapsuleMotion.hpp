#pragma once

#include "Collision.hpp"
#include "StepBuffers.hpp"

#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <array>

namespace cosmic::physics {

namespace motion {

// An overfull Jolt contact collector can drop a different body when the
// tree changes. Limit the *union* of potential blockers across all narrow
// phase passes, including intermediate step and snap tests. Each registered
// shape is a single convex primitive. Fail the query on overflow.
class Obstacles final : public JPH::BodyFilter {
public:
    static constexpr uint32_t limit=64;
private:
    const CosmicCapsuleMove& input;
    mutable std::array<uint32_t,limit*2> seen{};
    mutable uint32_t used=0;
    mutable bool exceeded=false;
public:
    explicit Obstacles(const CosmicCapsuleMove& q) : input(q) {}
    bool ShouldCollideLocked(const JPH::Body& body) const override {
        if (body.IsDynamic() || body.IsSensor() || body.GetUserData()==input.ignore ||
            !(input.mask & Layers::bit(body.GetObjectLayer()))) return false;
        // Body slots cannot change while the world gate is held.
        uint32_t key=body.GetID().GetIndex()+1;
        size_t slot=key % seen.size();
        while (seen[slot]) {
            if (seen[slot]==key) return true;
            slot=(slot+1)%seen.size();
        }
        if (used==limit) {
            exceeded=true;
            return false;
        }
        seen[slot]=key;
        ++used;
        return true;
    }
    void check(const JPH::CharacterVirtual& character) const {
        if (exceeded || character.GetMaxHitsExceeded())
            throw Failure{COSMIC_PHYSICS_CAPACITY,"Character query exceeded 64 potential obstacles"};
    }
};

inline bool ceiling(const JPH::CharacterVirtual& character) {
    for (const auto& c:character.GetActiveContacts())
        if (!c.mWasDiscarded && c.mHadCollision && c.mSurfaceNormal.GetY() < -0.5f) return true;
    return false;
}

inline CosmicCapsuleResult test(JPH::PhysicsSystem& solver,StepBuffers& buffers,JPH::TempAllocator& scratch,
                                float seconds,const CosmicCapsuleMove& q) {
    using Actor=JPH::CharacterVirtual;
    constexpr uint32_t bytes=uint32_t(sizeof(JPH::CharacterContact)*(Obstacles::limit+1));
    const StepBuffers::LocalArrays<bytes> temporary(buffers,scratch);
    Obstacles obstacles(q);

    // Copy an immutable template instead of consuming a new global
    // character ID on every query. This character is never registered.
    static const JPH::CharacterVirtualSettings defaults;
    const auto up=JPH::Vec3::sAxisY();
    const float skin=std::min(q.radius*0.1f,0.02f);
    JPH::CapsuleShape capsule(q.halfCylinderLength,q.radius-skin);
    capsule.SetEmbedded();
    auto config=defaults;
    config.mShape=&capsule;
    config.mCharacterPadding=skin;
    config.mShapeOffset=-skin*up;
    config.mMaxSlopeAngle=JPH::DegreesToRadians(q.slopeDegrees);
    config.mSupportingVolume=JPH::Plane(up,q.halfCylinderLength);
    config.mMaxNumHits=Obstacles::limit;
    config.mPredictiveContactDistance=std::min(q.radius*0.25f,0.1f);
    Actor character(&config,vector(q.position),JPH::Quat::sIdentity(),0,&solver);
    character.SetLinearVelocity(vector(q.velocity));

    // Reconstruct support before testing a move. No hidden controller
    // state, motor or inner body can survive this query.
    character.RefreshContacts({},{},obstacles,{},scratch);
    obstacles.check(character);
    const bool supported=character.IsSupported();
    Actor::ExtendedUpdateSettings step;
    // Test floor snap once, after refreshing support at the new location.
    // The last sweep can retain the old step's contact until that refresh.
    step.mStickToFloorStepDown=JPH::Vec3::sZero();
    step.mWalkStairsStepUp=q.stepUp*up;
    step.mWalkStairsMinStepForward=std::min(q.radius*0.1f,step.mWalkStairsMinStepForward);
    step.mWalkStairsStepForwardTest=std::min(q.radius*0.5f,step.mWalkStairsStepForwardTest);
    character.ExtendedUpdate(seconds,JPH::Vec3::sZero(),step,{},{},obstacles,{},scratch);
    obstacles.check(character);
    CosmicCapsuleResult result{};
    result.position=unpack(character.GetPosition());
    if (!bounded(result.position,body::maxPosition))
        throw Failure{COSMIC_PHYSICS_FAILED,"Character moved outside the supported world"};
    result.ceiling=uint32_t(ceiling(character));

    // Update reports contacts encountered during movement. The result
    // must describe support at the final position, even after a jump.
    character.RefreshContacts({},{},obstacles,{},scratch);
    obstacles.check(character);
    // A rounded edge can deflect a fast horizontal sweep a few
    // millimetres above the tread. Treat requested upward velocity as a
    // jump, but allow passive deflection to settle onto the new surface.
    if (q.snapDown>0 && supported && !character.IsSupported() && q.velocity.y<=0) {
        const bool snapped=character.StickToFloor(-q.snapDown*up,{},{},obstacles,{},scratch);
        obstacles.check(character);
        if (snapped) {
            result.position=unpack(character.GetPosition());
            if (!bounded(result.position,body::maxPosition))
                throw Failure{COSMIC_PHYSICS_FAILED,"Character snapped outside the supported world"};
        }
    }
    result.ceiling|=uint32_t(ceiling(character));
    using State=JPH::CharacterBase::EGroundState;
    switch (character.GetGroundState()) {
    case State::InAir: return result;
    case State::OnGround: result.support=COSMIC_FLOOR; break;
    case State::OnSteepGround: result.support=COSMIC_STEEP; break;
    case State::NotSupported: result.support=COSMIC_TOUCHING; break;
    }
    result.surface=character.GetGroundUserData();
    result.normal=unpack(character.GetGroundNormal());
    result.point=unpack(character.GetGroundPosition());
    result.surfaceVelocity=unpack(character.GetGroundVelocity());
    return result;
}

} // namespace motion
} // namespace cosmic::physics
