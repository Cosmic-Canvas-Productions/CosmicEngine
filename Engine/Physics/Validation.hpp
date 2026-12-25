#pragma once

#include "Physics.h"
#include "../Core/BodyRules.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cosmic::physics {

static_assert(sizeof(CosmicPhysicsSettings) == 48 && sizeof(CosmicBody) == 160);
static_assert(sizeof(CosmicPhysicsFrame) == 56 && sizeof(CosmicBodyPose) == 64);
static_assert(sizeof(CosmicContact) == 48 && sizeof(CosmicPhysicsCommand) == 36);
static_assert(sizeof(CosmicRay) == 40 && sizeof(CosmicRayHit) == 40);
static_assert(sizeof(CosmicShapeQuery)==72 && offsetof(CosmicShapeQuery,rotation)==40 &&
              offsetof(CosmicShapeQuery,displacement)==56);
static_assert(sizeof(CosmicCapsuleMove)==80 && offsetof(CosmicCapsuleMove,velocity)==24 &&
              offsetof(CosmicCapsuleMove,radius)==36 && offsetof(CosmicCapsuleMove,snapDown)==52 &&
              offsetof(CosmicCapsuleMove,up)==56 && offsetof(CosmicCapsuleMove,maxHits)==72);
static_assert(sizeof(CosmicCapsuleResult)==112 && offsetof(CosmicCapsuleResult,point)==24 &&
              offsetof(CosmicCapsuleResult,normal)==40 && offsetof(CosmicCapsuleResult,surfaceVelocity)==56 &&
              offsetof(CosmicCapsuleResult,dynamicBody)==72 && offsetof(CosmicCapsuleResult,dynamicNormal)==96);
static_assert(sizeof(CosmicShapeHit)==48 && offsetof(CosmicShapeHit,fraction)==20 &&
              offsetof(CosmicShapeHit,sensor)==40);
static_assert(offsetof(CosmicBody, position) == 40 && offsetof(CosmicBody, mass) == 92);
static_assert(offsetof(CosmicPhysicsFrame, suspended) == 48 && offsetof(CosmicPhysicsFrame, membershipChanges) == 52);
static_assert(offsetof(CosmicBodyPose, rotation) == 20 && offsetof(CosmicBodyPose, active) == 60 &&
              offsetof(CosmicBodyPose, suspended) == 62);

inline constexpr uint32_t maxBodies = body::maxCount;
using body::maxCommands;
using body::maxLinear;
using body::maxAngular;

struct Failure {
    int32_t code;
    const char* text;
    uint64_t object{};
    CosmicPhysicsBudgetInfo budget{};
};

static_assert(sizeof(CosmicPhysicsBudgetInfo)==40);
inline Failure exhausted(uint32_t flags,const char* text,uint32_t capacity,uint64_t required=0,uint64_t object=0) {
    Failure failure{COSMIC_PHYSICS_CAPACITY,text,object};
    failure.budget.exhausted=flags;
    failure.budget.capacity=capacity;
    failure.budget.required=required;
    return failure;
}

inline void require(bool test, const char* text, uint64_t object = 0) {
    if (!test) throw Failure{COSMIC_PHYSICS_ARGUMENT,text,object};
}

inline void validateBatch(const CosmicPhysicsCommand* commands,uint32_t count,CosmicPhysicsFrame* frame) {
    require(frame && (!count || commands),"Invalid physics command batch or missing frame");
    if (count>maxCommands)
        throw exhausted(COSMIC_BUDGET_COMMANDS,"Physics command limit exceeded",maxCommands,count);
}

using body::range;
using body::bounded;
using body::lengthSquared;
using body::speed;

inline bool unit(CosmicQuaternion q) {
    return range(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w,0.999f,1.001f);
}

inline void validate(const CosmicPhysicsSettings& cfg, uint32_t count) {
    require(cfg.version == COSMIC_PHYSICS_VERSION && !cfg.reserved,"Unsupported physics settings version");
    if (count>maxBodies)
        throw exhausted(COSMIC_BUDGET_BODIES,"Physics body limit exceeded. Reduce active and reserved bodies",maxBodies,count);
    require(range(cfg.deltaSeconds,0.001f,1.0f/15),"Invalid fixed step or substep count");
    if (const char* problem=body::settingsIssue(cfg)) throw Failure{COSMIC_PHYSICS_ARGUMENT,problem};
}

inline void validate(const CosmicBody& b) {
    const auto id = b.object;
    require(id && !b.reserved,"Invalid physics body identity or reserved data",id);
    auto authored=b;
    if (b.flags&COSMIC_RESTORE_DRIVEN) {
        require(b.motion==COSMIC_DYNAMIC && !(b.flags&COSMIC_START_SUSPENDED),"Only present dynamic bodies can restore a drive",id);
        authored.flags&=~uint32_t(COSMIC_RESTORE_DRIVEN);
    }
    if (const char* problem = body::issue(authored)) throw Failure{COSMIC_PHYSICS_ARGUMENT,problem,id};
    require(bounded(b.position,body::maxPosition) && unit(b.rotation),"Invalid body position or rotation",id);
    const auto& q=b.referenceRotation;
    require((body::stationary(b.referencePosition) && q.x==0 && q.y==0 && q.z==0 && q.w==0) ||
            (bounded(b.referencePosition,body::maxPosition) && unit(q)),"Invalid joint reference pose",id);
}

inline void validate(const CosmicRay& ray) {
    require(bounded(ray.origin,100000) && bounded(ray.displacement,200000) &&
            lengthSquared(ray.displacement) >= 1.0e-12f,"Expected a finite ray segment");
    require(ray.includeSensors <= 1,"Invalid ray filter");
}

// Callers limit both counts to the world limit before forming byte sizes.
inline bool separate(const auto* a, size_t x, const auto* b, size_t y) {
    if (!x || !y) return true;
    const auto first = reinterpret_cast<uintptr_t>(a);
    const auto second = reinterpret_cast<uintptr_t>(b);
    return first < second ? second-first >= x*sizeof(*a) : first-second >= y*sizeof(*b);
}

inline void validate(const CosmicCapsuleMove& q) {
    require(range(lengthSquared(q.up),.999f,1.001f),"Character capsule up must be a unit direction");
    require(q.includeDynamic<=1 && !q.reserved,"Invalid character movement options");
    require(q.maxHits<=4096,"Use at most 4096 character contacts per pass");
    require(bounded(q.position,body::maxPosition) && speed(q.velocity,body::maxLinear),
            "Invalid character position or velocity");
    require(body::range(q.radius,0.02f,100.0f) && body::range(q.halfCylinderLength,0.01f,100.0f),
            "Invalid character capsule dimensions");
    require(body::range(q.slopeDegrees,1.0f,89.0f),"Character slope limit must be 1 to 89 degrees");
    require(body::range(q.stepUp,0,10) && body::range(q.snapDown,0,10),
            "Step height and floor snap must be 0 to 10 metres");
}

inline void validate(const CosmicShapeQuery& query) {
    if (const char* problem=body::shapeIssue(query.shape,query.size))
        throw Failure{COSMIC_PHYSICS_ARGUMENT,problem};
    require(bounded(query.origin,body::maxPosition) && unit(query.rotation),"Invalid shape position or rotation");
    require(bounded(query.displacement,200000) &&
            (body::stationary(query.displacement) || lengthSquared(query.displacement)>=1.0e-12f),
            "Expected an overlap or a finite sweep segment");
    require(query.includeSensors<=1,"Invalid shape filter");
}

} // namespace cosmic::physics
