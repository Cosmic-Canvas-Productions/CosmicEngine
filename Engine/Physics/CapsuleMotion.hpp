#pragma once

#include "Collision.hpp"
#include "StepBuffers.hpp"

#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>

namespace cosmic::physics {

namespace motion {

// The broad phase may return hundreds of overlapping tile bounds without
// a single real contact. Only the narrow-phase contact array has a limit.
class Obstacles final : public JPH::BodyFilter {
    const CosmicCapsuleMove& input;
    const Layers& layers;
public:
    Obstacles(const CosmicCapsuleMove& q,const Layers& table) : input(q),layers(table) {}
    bool ShouldCollideLocked(const JPH::Body& body) const override {
        return (!body.IsDynamic() || input.includeDynamic) && !body.IsSensor() &&
            body.GetUserData()!=input.ignore && (input.mask & layers.bit(body.GetObjectLayer()));
    }
};

// CharacterVirtual resets MaxHitsExceeded each time it gathers contacts,
// potentially several times inside ExtendedUpdate. Latch it before each
// broad phase traversal, even if the next query will find no nearby body.
// A nonempty tree is guaranteed after overflow because the world is locked.
class Passes final : public JPH::BroadPhaseLayerFilter {
    const JPH::CharacterVirtual& actor;
    mutable bool exceeded=false;
public:
    explicit Passes(const JPH::CharacterVirtual& character) : actor(character) {}
    bool ShouldCollide(JPH::BroadPhaseLayer) const override {
        exceeded=exceeded || actor.GetMaxHitsExceeded();
        return !exceeded;
    }
    void check() const {
        if (exceeded || actor.GetMaxHitsExceeded())
            throw exhausted(COSMIC_BUDGET_CHARACTER_HITS,"Character contact limit exceeded. Increase MaxHits or narrow the layer mask",
                            actor.GetMaxNumHits(),uint64_t(actor.GetMaxNumHits())+1);
    }
};

// Dynamic obstacles can carry or block a character. A prediction must
// never wake or push them. Record the strongest closing contact so game
// code can explicitly queue a force or impulse at the point of contact.
class Response final : public JPH::CharacterContactListener {
    const JPH::Vec3 velocity;
    CosmicCapsuleResult& result;
    void receive(const JPH::CharacterContact& c,JPH::CharacterContactSettings& settings) {
        settings.mCanReceiveImpulses=false;
        if (c.mMotionTypeB!=JPH::EMotionType::Dynamic) return;
        const float closing=(c.mLinearVelocity-velocity).Dot(c.mContactNormal);
        if (closing<=0 || closing<result.closingSpeed ||
            (closing==result.closingSpeed && c.mUserData>=result.dynamicBody)) return;
        result.dynamicBody=c.mUserData;
        result.dynamicPoint=unpack(c.mPosition);
        result.dynamicNormal=unpack(c.mContactNormal);
        result.closingSpeed=closing;
    }
public:
    Response(JPH::Vec3Arg v,CosmicCapsuleResult& out) : velocity(v),result(out) {}
    void OnContactAdded(const JPH::CharacterVirtual*,const JPH::CharacterContact& c,
                        JPH::CharacterContactSettings& settings) override { receive(c,settings); }
    void OnContactPersisted(const JPH::CharacterVirtual*,const JPH::CharacterContact& c,
                            JPH::CharacterContactSettings& settings) override { receive(c,settings); }
};

inline bool ceiling(const JPH::CharacterVirtual& character) {
    for (const auto& c:character.GetActiveContacts())
        if (!c.mWasDiscarded && c.mHadCollision && c.mSurfaceNormal.Dot(character.GetUp()) < -0.5f) return true;
    return false;
}

inline CosmicCapsuleResult test(JPH::PhysicsSystem& solver,const Layers& layers,StepBuffers& buffers,JPH::TempAllocator& scratch,
                                float seconds,const CosmicCapsuleMove& q) {
    using Actor=JPH::CharacterVirtual;
    const uint32_t limit=q.maxHits ? q.maxHits : 256u;
    const auto bytes=uint32_t(sizeof(JPH::CharacterContact)*std::max(16u,limit+1));
    const StepBuffers::LocalArrays temporary(buffers,scratch,bytes,q.includeDynamic!=0);
    CosmicCapsuleResult result{};
    Response response(vector(q.velocity),result);
    Obstacles obstacles(q,layers);

    // Copy an immutable template instead of consuming a new global
    // character ID on every query. This character is never registered.
    static const JPH::CharacterVirtualSettings defaults;
    const auto localUp=JPH::Vec3::sAxisY();
    const auto up=vector(q.up).Normalized();
    const auto rotation=JPH::Quat::sFromTo(localUp,up);
    const float skin=std::min(q.radius*0.1f,0.02f);
    JPH::CapsuleShape capsule(q.halfCylinderLength,q.radius-skin);
    capsule.SetEmbedded();
    auto config=defaults;
    config.mShape=&capsule;
    config.mCharacterPadding=skin;
    config.mShapeOffset=-skin*localUp;
    config.mUp=up;
    config.mMass=0;
    config.mMaxStrength=0;
    config.mMaxSlopeAngle=JPH::DegreesToRadians(q.slopeDegrees);
    config.mSupportingVolume=JPH::Plane(localUp,q.halfCylinderLength);
    config.mMaxNumHits=limit;
    config.mHitReductionCosMaxAngle=-1;
    config.mPredictiveContactDistance=std::min(q.radius*0.25f,0.1f);
    Actor character(&config,vector(q.position),rotation,0,&solver);
    if (q.includeDynamic) character.SetListener(&response);
    Passes passes(character);
    character.SetLinearVelocity(vector(q.velocity));

    // Reconstruct support before testing a move. No hidden controller
    // state, motor or inner body can survive this query.
    character.RefreshContacts(passes,{},obstacles,{},scratch);
    passes.check();
    const bool supported=character.IsSupported();
    Actor::ExtendedUpdateSettings step;
    // Test floor snap once, after refreshing support at the new location.
    // The last sweep can retain the old step's contact until that refresh.
    step.mStickToFloorStepDown=JPH::Vec3::sZero();
    step.mWalkStairsStepUp=q.stepUp*up;
    step.mWalkStairsMinStepForward=std::min(q.radius*0.1f,step.mWalkStairsMinStepForward);
    step.mWalkStairsStepForwardTest=std::min(q.radius*0.5f,step.mWalkStairsStepForwardTest);
    character.ExtendedUpdate(seconds,JPH::Vec3::sZero(),step,passes,{},obstacles,{},scratch);
    passes.check();
    result.position=unpack(character.GetPosition());
    if (!bounded(result.position,body::maxPosition))
        throw Failure{COSMIC_PHYSICS_FAILED,"Character moved outside the supported world"};
    result.ceiling=uint32_t(ceiling(character));

    // Update reports contacts encountered during movement. The result
    // must describe support at the final position, even after a jump.
    character.RefreshContacts(passes,{},obstacles,{},scratch);
    passes.check();
    // A rounded edge can deflect a fast horizontal sweep a few
    // millimetres above the tread. Treat requested upward velocity as a
    // jump, but allow passive deflection to settle onto the new surface.
    if (q.snapDown>0 && supported && !character.IsSupported() && vector(q.velocity).Dot(up)<=0) {
        const bool snapped=character.StickToFloor(-q.snapDown*up,passes,{},obstacles,{},scratch);
        passes.check();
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
    result.dynamicSupport=uint32_t(solver.GetBodyInterfaceNoLock().GetMotionType(
        character.GetGroundBodyID())==JPH::EMotionType::Dynamic);
    result.normal=unpack(character.GetGroundNormal());
    result.point=unpack(character.GetGroundPosition());
    result.surfaceVelocity=unpack(character.GetGroundVelocity());
    return result;
}

} // namespace motion
} // namespace cosmic::physics
