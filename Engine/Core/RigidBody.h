#pragma once

// Authoring data shared by scenes, scripts and the optional solver.
// A caller lends geometry spans for one command. Scene components own
// immutable copies. The solver builds its own shapes during open.
#include <stdint.h>

enum CosmicMotion {
    COSMIC_STATIC = 0,
    COSMIC_KINEMATIC = 1,
    COSMIC_DYNAMIC = 2
};

enum CosmicShape {
    COSMIC_BOX = 1,       // half extents in x, y, z
    COSMIC_SPHERE = 2,    // radius in x
    COSMIC_CAPSULE = 3,   // radius in x, half cylinder length in y, local +Y axis
    COSMIC_COMPOUND = 4,  // one or more locally placed parts
    COSMIC_CONVEX_HULL = 5,
    COSMIC_TRIANGLE_MESH = 6 // static only, counterclockwise front faces
};

enum CosmicBodyFlags {
    COSMIC_SENSOR = 1u,           // contact events without response
    COSMIC_CONTINUOUS = 2u,       // linear cast for dynamic solids or swept overlap for sensors
    COSMIC_NO_SLEEP = 4u,
    COSMIC_LOCK_ROTATION = 8u,
    COSMIC_START_SUSPENDED = 16u  // retain this slot outside the collision world until resumed
};

typedef struct CosmicVector3 { float x, y, z; } CosmicVector3;
typedef struct CosmicQuaternion { float x, y, z, w; } CosmicQuaternion;

// Each part has a rigid pose in the body frame. Parts consume consecutive
// ranges of the shared geometry arrays. Indices are zero based relative to
// each part's own vertex range. Primitives consume neither array.
typedef struct CosmicColliderPart {
    uint32_t shape;
    CosmicVector3 size, position;
    CosmicQuaternion rotation;
    uint32_t vertexCount, indexCount;
} CosmicColliderPart;

enum CosmicJointKind {
    COSMIC_HINGE = 1,   // angle limits in radians, friction torque in N m
    COSMIC_SLIDER = 2,  // distance limits in metres, friction force in N
    COSMIC_POINT = 3,   // ball and socket
    COSMIC_FIXED = 4
};
enum CosmicJointFlags { COSMIC_COLLIDE_CONNECTED = 1u };

// Attach a dynamic body to the world (other=0) or a second body. The
// pivot and unit axis are local to the owner. Its authored pose defines
// the initial joint frame and zero angle or translation. Point and fixed
// joints take a zero axis, limits and friction.
typedef struct CosmicJoint {
    uint64_t other;
    uint32_t kind, flags;
    CosmicVector3 pivot, axis;
    float minimum, maximum, friction;
    uint32_t reserved;
} CosmicJoint;

// Null unless the body has extra geometry or joints. A standalone hull
// or mesh uses one part of that type, at the origin with identity rotation.
// A simple primitive uses no parts. All unused dimensions are zero.
typedef struct CosmicBodyGeometry {
    const CosmicColliderPart* parts;
    const CosmicVector3* vertices;
    const uint32_t* indices;
    const CosmicJoint* joints;
    uint32_t partCount, vertexCount, indexCount, jointCount;
} CosmicBodyGeometry;

// Metres, seconds, kilograms and radians. Size is relative to the rigid
// root, independent of any visual scale below it. A collision requires
// each 32-bit mask to admit the other object's layer (0..31). The
// legacy default mask 255 retains its original eight enabled layers.
typedef struct CosmicRigidBody {
    uint32_t motion, shape, flags, layer, mask;
    CosmicVector3 size, linear, angular;
    float mass, friction, restitution, linearDamping, angularDamping, gravityFactor;
    const CosmicBodyGeometry* geometry;
} CosmicRigidBody;

// A saved scene can own the solver settings, even if it has no scripts.
// The engine supplies the tick duration. Workers include the calling thread.
typedef struct CosmicScenePhysics {
    CosmicVector3 gravity;
    uint32_t workers, steps, maxPairs, maxConstraints, maxEvents, scratchBytes, maxCommands;
} CosmicScenePhysics;
