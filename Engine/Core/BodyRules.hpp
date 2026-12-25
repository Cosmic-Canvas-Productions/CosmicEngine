#pragma once

#include "RigidBody.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace cosmic::body {

static_assert(sizeof(CosmicRigidBody) == 88 && offsetof(CosmicRigidBody,mass) == 56);
static_assert(sizeof(CosmicBodyGeometry)==48 && sizeof(CosmicColliderPart)==52 && sizeof(CosmicJoint)==56);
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
    if (cfg.maxPairs < 64 || cfg.maxPairs > 1048576) return "maxPairs must be between 64 and 1048576";
    if (cfg.maxConstraints < 64 || cfg.maxConstraints > 262144) return "maxConstraints must be between 64 and 262144";
    if (cfg.maxEvents < 1 || cfg.maxEvents > 1048576) return "maxEvents must be between 1 and 1048576";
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

inline constexpr uint32_t maxParts=1024, maxVertices=1u<<20, maxIndices=3u<<20, maxJoints=256;
inline size_t geometryBytes(const CosmicBodyGeometry* details) noexcept {
    if (!details) return 0;
    return sizeof(*details)+sizeof(CosmicColliderPart)*details->partCount+
           sizeof(CosmicVector3)*details->vertexCount+sizeof(uint32_t)*details->indexCount+
           sizeof(CosmicJoint)*details->jointCount;
}

inline const char* jointIssue(const CosmicJoint& joint) noexcept {
    if (joint.reserved || (joint.flags&~uint32_t(COSMIC_COLLIDE_CONNECTED)) ||
        (!joint.other && joint.flags) || !bounded(joint.pivot,maxPosition))
        return "Invalid joint settings or local anchor";
    switch (joint.kind) {
        case COSMIC_HINGE:
        case COSMIC_SLIDER: {
            const float limit=joint.kind==COSMIC_HINGE ? 3.14159265358979323846f : maxPosition;
            if (!range(lengthSquared(joint.axis),.999f,1.001f)) return "A joint needs a unit local axis";
            if (!range(joint.minimum,-limit,0) || !range(joint.maximum,0,limit) || joint.minimum>=joint.maximum)
                return "Invalid joint limits. Include the initial pose at zero";
            if (!range(joint.friction,0,1e8f)) return "Invalid joint friction";
            break;
        }
        case COSMIC_POINT:
        case COSMIC_FIXED:
            if (!stationary(joint.axis) || !zero(joint.minimum) || !zero(joint.maximum) || !zero(joint.friction))
                return "A point or fixed joint has no axis, limits or friction";
            break;
        default: return "Unknown joint type";
    }
    return nullptr;
}

// Use a longest edge, largest-area triangle and largest support distance
// in double precision. Reject a flat point cloud before asking for inertia.
struct Delta {
    double x,y,z;
    Delta cross(Delta b) const noexcept { return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x}; }
    double dot(Delta b) const noexcept { return x*b.x+y*b.y+z*b.z; }
    double square() const noexcept { return dot(*this); }
};
inline Delta difference(CosmicVector3 a,CosmicVector3 b) noexcept {
    return {double(a.x)-b.x,double(a.y)-b.y,double(a.z)-b.z};
}
inline bool solid(const CosmicVector3* points,uint32_t count) noexcept {
    Delta edge{},normal{};
    for (uint32_t i=1;i<count;++i) {
        const auto v=difference(points[i],points[0]);
        if (v.square()>edge.square()) edge=v;
    }
    for (uint32_t i=1;i<count;++i) {
        const auto n=edge.cross(difference(points[i],points[0]));
        if (n.square()>normal.square()) normal=n;
    }
    const double threshold=1e-6*normal.square();
    for (uint32_t i=1;i<count;++i) {
        const double side=normal.dot(difference(points[i],points[0]));
        if (side*side>threshold) return true;
    }
    return false;
}

inline const char* geometryIssue(const auto& b) noexcept {
    const auto* g=b.geometry;
    const bool simple=b.shape<=COSMIC_CAPSULE;
    if (simple) {
        if (const char* problem=shapeIssue(b.shape,b.size)) return problem;
        if (!g) return nullptr;
        if (g->partCount || !g->jointCount) return "A primitive has no collision parts";
    } else {
        if (b.shape>COSMIC_TRIANGLE_MESH) return "Unknown collision shape";
        if (!stationary(b.size)) return "Complex geometry takes dimensions from its parts";
        if (!g || !g->partCount) return "Missing collision geometry";
    }
    if (g->partCount>maxParts || g->vertexCount>maxVertices || g->indexCount>maxIndices ||
        g->jointCount>maxJoints) return "Exceeded the per-body collision geometry or joint budget";
    if ((g->partCount && !g->parts) || (g->vertexCount && !g->vertices) ||
        (g->indexCount && !g->indices) || (g->jointCount && !g->joints)) return "Missing collision data";
    if (g->jointCount && b.motion!=COSMIC_DYNAMIC) return "Attach joints to a dynamic body";
    for (uint32_t i=0;i<g->jointCount;++i)
        if (const char* problem=jointIssue(g->joints[i])) return problem;
    for (uint32_t i=0;i<g->vertexCount;++i)
        if (!bounded(g->vertices[i],maxPosition)) return "Invalid collision vertex";

    uint32_t base=0,first=0;
    for (uint32_t i=0;i<g->partCount;++i) {
        const auto& p=g->parts[i];
        const auto q=p.rotation;
        if (!bounded(p.position,maxPosition) || !range(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w,.999f,1.001f))
            return "A collision part needs a finite position and unit rotation";
        if (b.shape!=COSMIC_COMPOUND && (g->partCount!=1 || p.shape!=b.shape ||
            !stationary(p.position) || q.x!=0 || q.y!=0 || q.z!=0 || q.w!=1))
            return "Use a compound to offset or rotate a mesh or hull";
        if (p.vertexCount>g->vertexCount-base || p.indexCount>g->indexCount-first)
            return "Incomplete collision part data";
        if (p.shape<=COSMIC_CAPSULE) {
            if (const char* problem=shapeIssue(p.shape,p.size)) return problem;
            if (p.vertexCount || p.indexCount) return "A primitive has no collision vertices or indices";
        } else if (!stationary(p.size)) return "Mesh and hull dimensions come from their vertices";
        else if (p.shape==COSMIC_CONVEX_HULL) {
            if (p.indexCount || p.vertexCount<4 || !solid(g->vertices+base,p.vertexCount))
                return "A convex hull requires noncoplanar points and no indices";
        } else if (p.shape==COSMIC_TRIANGLE_MESH) {
            if (b.motion!=COSMIC_STATIC) return "Concave triangle meshes require static motion. Use convex parts for moving objects";
            if (p.vertexCount<3 || p.indexCount<3 || p.indexCount%3) return "Expected indexed collision triangles";
            for (uint32_t k=first;k<first+p.indexCount;k+=3) {
                const auto a=g->indices[k],c=g->indices[k+1],d=g->indices[k+2];
                if (a>=p.vertexCount || c>=p.vertexCount || d>=p.vertexCount)
                    return "Collision triangle index out of range";
                const auto* v=g->vertices+base;
                if (difference(v[c],v[a]).cross(difference(v[d],v[a])).square()<=1e-24)
                    return "Degenerate collision triangle";
            }
        } else return "Expected primitive, convex or mesh collision part";
        base+=p.vertexCount;
        first+=p.indexCount;
    }
    if (base!=g->vertexCount || first!=g->indexCount) return "Unused collision data";
    return nullptr;
}

inline const char* issue(const auto& b) noexcept {
    constexpr uint32_t known = COSMIC_SENSOR | COSMIC_CONTINUOUS | COSMIC_NO_SLEEP |
                               COSMIC_LOCK_ROTATION | COSMIC_START_SUSPENDED;
    if (b.motion > COSMIC_DYNAMIC || (b.flags & ~known)) return "Unknown motion type or physics flags";
    if (b.layer >= 32) return "Collision layer must be 0 to 31";
    if (!speed(b.linear,maxLinear) || !speed(b.angular,maxAngular)) return "Invalid initial velocity";
    const bool dynamic = b.motion == COSMIC_DYNAMIC;
    if (dynamic ? !range(b.mass,0.001f,1000000) : !zero(b.mass)) return "Invalid body mass";
    if (!dynamic && (!stationary(b.linear) || !stationary(b.angular)))
        return "Only dynamic bodies accept initial velocity";
    if (!dynamic && (b.flags & (COSMIC_LOCK_ROTATION | COSMIC_NO_SLEEP)))
        return "These flags require a dynamic body";
    if ((b.flags & COSMIC_START_SUSPENDED) && (!stationary(b.linear) || !stationary(b.angular)))
        return "Suspended bodies start at rest";
    if (!dynamic && (b.flags & COSMIC_CONTINUOUS) && !(b.flags & COSMIC_SENSOR))
        return "Continuous collision requires a dynamic solid or a sensor";
    if ((b.flags & COSMIC_LOCK_ROTATION) && !stationary(b.angular)) return "Rotation is locked";
    if (!range(b.friction,0,10) || !range(b.restitution,0,1) || !range(b.linearDamping,0,1) ||
        !range(b.angularDamping,0,1) || !range(b.gravityFactor,-100,100))
        return "Invalid physics material or damping";
    return geometryIssue(b);
}

} // namespace cosmic::body
