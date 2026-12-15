#pragma once

#include "RigidBody.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace cosmic::body {

static_assert(sizeof(CosmicRigidBody) == 80 && offsetof(CosmicRigidBody,mass) == 56);
inline constexpr uint32_t maxCount = 65'536;
inline constexpr float maxLinear = 1000, maxAngular = 200, maxPosition = 100'000;

inline bool range(float v, float low, float high) {
    // All bounds are finite. Both comparisons reject NaNs.
    return v >= low && v <= high;
}
inline bool bounded(CosmicVector3 v, float limit) {
    return range(v.x,-limit,limit) && range(v.y,-limit,limit) && range(v.z,-limit,limit);
}
inline float lengthSquared(CosmicVector3 v) {
    return v.x*v.x + v.y*v.y + v.z*v.z;
}
// Accept both signs of zero. Don't use a squared norm to decide whether
// a component is present. Squaring 1e-26f already rounds to zero.
inline bool zero(float v) noexcept {
    return (std::bit_cast<uint32_t>(v) & 0x7fff'ffffu) == 0;
}
inline bool stationary(CosmicVector3 v) noexcept {
    return zero(v.x) && zero(v.y) && zero(v.z);
}
inline bool speed(CosmicVector3 v, float limit) noexcept {
    if (bounded(v,limit*.5f)) return true;
    if (!bounded(v,limit)) return false;
    // The squares of float components fit exactly in a double. Spend the
    // budget largest first so an orthogonal velocity cannot round away at
    // the boundary. Keep PhysicsWorld.WithinSpeed in sync.
    double x = double(v.x)*v.x, y = double(v.y)*v.y, z = double(v.z)*v.z;
    if (x < y) std::swap(x,y);
    if (y < z) std::swap(y,z);
    if (x < y) std::swap(x,y);
    return z <= (double(limit)*limit-x)-y;
}

static_assert(sizeof(CosmicScenePhysics)==40 && offsetof(CosmicScenePhysics,workers)==12);

inline constexpr uint32_t maxCommands = maxCount*8;

inline const char* settingsIssue(const auto& cfg) noexcept {
    if (cfg.workers < 1 || cfg.workers > 16) return "Expected one to sixteen workers including the caller";
    if (cfg.steps < 1 || cfg.steps > 8) return "Invalid fixed step or substep count";
    if (cfg.maxPairs < 64 || cfg.maxPairs > 1048576 || cfg.maxConstraints < 64 ||
        cfg.maxConstraints > 262144 || cfg.maxEvents < 1 || cfg.maxEvents > 1048576)
        return "Invalid pair, constraint or contact event capacity";
    if (cfg.scratchBytes < 1024 || cfg.scratchBytes > (512u<<20)) return "Invalid physics scratch capacity";
    if (!bounded(cfg.gravity,10000)) return "Invalid gravity vector";
    if constexpr (requires { cfg.maxCommands; })
        if (!cfg.maxCommands || cfg.maxCommands > maxCommands) return "Invalid physics command capacity";
    return nullptr;
}

// Both CosmicRigidBody and the solver's initial CosmicBody contain these
// fields. Keep one set of numeric limits for play, import and editing.
inline const char* shapeIssue(uint32_t shape, CosmicVector3 size) noexcept {
    const auto extent = [](float x) { return range(x,0.01f,10000); };
    switch (shape) {
        case COSMIC_BOX:
            if (!extent(size.x) || !extent(size.y) || !extent(size.z)) return "Invalid box half extents";
            break;
        case COSMIC_SPHERE:
            if (!extent(size.x) || !zero(size.y) || !zero(size.z)) return "Invalid sphere radius";
            break;
        case COSMIC_CAPSULE:
            if (!extent(size.x) || !extent(size.y) || !zero(size.z)) return "Invalid capsule dimensions";
            break;
        default: return "Unknown collision shape";
    }
    return nullptr;
}

inline const char* issue(const auto& b) noexcept {
    constexpr uint32_t known = COSMIC_SENSOR | COSMIC_CONTINUOUS | COSMIC_NO_SLEEP |
                               COSMIC_LOCK_ROTATION | COSMIC_START_SUSPENDED;
    if (b.motion > COSMIC_DYNAMIC || (b.flags & ~known)) return "Unknown motion type or physics flags";
    if (b.layer >= 8 || b.mask > 255) return "Invalid collision layer or mask";
    if (!speed(b.linear,maxLinear) || !speed(b.angular,maxAngular)) return "Invalid initial velocity";
    const bool dynamic = b.motion == COSMIC_DYNAMIC;
    if (dynamic ? !range(b.mass,0.001f,1000000) : !zero(b.mass)) return "Invalid body mass";
    if (!dynamic && (!stationary(b.linear) || !stationary(b.angular)))
        return "Only dynamic bodies accept initial velocity";
    if (!dynamic && (b.flags & (COSMIC_CONTINUOUS | COSMIC_LOCK_ROTATION | COSMIC_NO_SLEEP)))
        return "These flags require a dynamic body";
    if ((b.flags & COSMIC_START_SUSPENDED) && (!stationary(b.linear) || !stationary(b.angular)))
        return "Suspended bodies start at rest";
    if ((b.flags & COSMIC_CONTINUOUS) && (b.flags & COSMIC_SENSOR)) return "Continuous sensors are unsupported";
    if ((b.flags & COSMIC_LOCK_ROTATION) && !stationary(b.angular)) return "Rotation is locked";
    if (!range(b.friction,0,10) || !range(b.restitution,0,1) || !range(b.linearDamping,0,1) ||
        !range(b.angularDamping,0,1) || !range(b.gravityFactor,-100,100))
        return "Invalid physics material or damping";
    return shapeIssue(b.shape,b.size);
}

} // namespace cosmic::body
