#pragma once

#include "Physics.h"
#include "../Core/BodyRules.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cosmic::physics {

static_assert(sizeof(CosmicPhysicsSettings) == 48 && sizeof(CosmicBody) == 120);
static_assert(sizeof(CosmicPhysicsFrame) == 56 && sizeof(CosmicBodyPose) == 64);
static_assert(sizeof(CosmicContact) == 48 && sizeof(CosmicPhysicsCommand) == 36);
static_assert(sizeof(CosmicRay) == 40 && sizeof(CosmicRayHit) == 40);
static_assert(sizeof(CosmicShapeQuery)==72 && offsetof(CosmicShapeQuery,rotation)==40 &&
              offsetof(CosmicShapeQuery,displacement)==56);
static_assert(sizeof(CosmicCapsuleMove)==56 && offsetof(CosmicCapsuleMove,velocity)==24 &&
              offsetof(CosmicCapsuleMove,radius)==36 && offsetof(CosmicCapsuleMove,snapDown)==52);
static_assert(sizeof(CosmicCapsuleResult)==72 && offsetof(CosmicCapsuleResult,point)==24 &&
              offsetof(CosmicCapsuleResult,normal)==40 && offsetof(CosmicCapsuleResult,surfaceVelocity)==56);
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
};

inline void require(bool test, const char* text, uint64_t object = 0) {
    if (!test) throw Failure{COSMIC_PHYSICS_ARGUMENT,text,object};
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
    require(count <= maxBodies,"Physics body limit exceeded");
    require(range(cfg.deltaSeconds,0.001f,1.0f/15),"Invalid fixed step or substep count");
    if (const char* problem=body::settingsIssue(cfg)) throw Failure{COSMIC_PHYSICS_ARGUMENT,problem};
}

inline void validate(const CosmicBody& b) {
    const auto id = b.object;
    require(id && !b.reserved,"Invalid physics body identity or reserved data",id);
    if (const char* problem = body::issue(b)) throw Failure{COSMIC_PHYSICS_ARGUMENT,problem,id};
    require(bounded(b.position,body::maxPosition) && unit(b.rotation),"Invalid body position or rotation",id);
}

inline void validate(const CosmicRay& ray) {
    require(bounded(ray.origin,100000) && bounded(ray.displacement,200000) &&
            lengthSquared(ray.displacement) >= 1.0e-12f,"Expected a finite ray segment");
    require(ray.mask <= 255 && ray.includeSensors <= 1,"Invalid ray filter");
}

// Callers limit both counts to the world limit before forming byte sizes.
inline bool separate(const auto* a, size_t x, const auto* b, size_t y) {
    if (!x || !y) return true;
    const auto first = reinterpret_cast<uintptr_t>(a);
    const auto second = reinterpret_cast<uintptr_t>(b);
    return first < second ? second-first >= x*sizeof(*a) : first-second >= y*sizeof(*b);
}

inline void validate(const CosmicCapsuleMove& q) {
    require(q.mask<=255,"Invalid character layer mask");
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
    require(query.mask<=255 && query.includeSensors<=1,"Invalid shape filter");
}

} // namespace cosmic::physics
