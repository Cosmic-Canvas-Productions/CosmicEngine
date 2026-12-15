#pragma once

// Authoring data shared by scenes, scripts and the optional solver.
// No world, pointers or runtime handles belong in these values.
#include <stdint.h>

enum CosmicMotion {
    COSMIC_STATIC = 0,
    COSMIC_KINEMATIC = 1,
    COSMIC_DYNAMIC = 2
};

enum CosmicShape {
    COSMIC_BOX = 1,       // half extents in x, y, z
    COSMIC_SPHERE = 2,    // radius in x
    COSMIC_CAPSULE = 3    // radius in x, half cylinder length in y, local +Y axis
};

enum CosmicBodyFlags {
    COSMIC_SENSOR = 1u,           // contact events without response
    COSMIC_CONTINUOUS = 2u,       // linear cast for dynamic solids
    COSMIC_NO_SLEEP = 4u,
    COSMIC_LOCK_ROTATION = 8u,
    COSMIC_START_SUSPENDED = 16u  // retain this slot outside the collision world until resumed
};

typedef struct CosmicVector3 { float x, y, z; } CosmicVector3;

// Metres, seconds, kilograms and radians. Size is relative to the rigid
// root, independent of any visual scale below it. A collision requires
// each mask to admit the other object's layer.
typedef struct CosmicRigidBody {
    uint32_t motion, shape, flags, layer, mask;
    CosmicVector3 size, linear, angular;
    float mass, friction, restitution, linearDamping, angularDamping, gravityFactor;
} CosmicRigidBody;

// A saved scene can own the solver settings, even if it has no scripts.
// The engine supplies the tick duration. Workers include the calling thread.
typedef struct CosmicScenePhysics {
    CosmicVector3 gravity;
    uint32_t workers, steps, maxPairs, maxConstraints, maxEvents, scratchBytes, maxCommands;
} CosmicScenePhysics;
