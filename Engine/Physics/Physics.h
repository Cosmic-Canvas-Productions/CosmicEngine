#pragma once

// Cosmic's optional fixed-step rigid body module. All data is copied.
// Coordinates and rotations are right-handed. Use metres, seconds, kg,
// radians and unit quaternions in x,y,z,w order. Configure gravity in
// the same world frame as the scene. The caller owns the simulation clock.

#include "../Core/RigidBody.h"

#if defined(COSMIC_PHYSICS_STATIC)
#  define COSMIC_PHYSICS_API
#elif defined(_WIN32)
#  if defined(COSMIC_PHYSICS_BUILD)
#    define COSMIC_PHYSICS_API __declspec(dllexport)
#  else
#    define COSMIC_PHYSICS_API __declspec(dllimport)
#  endif
#else
#  define COSMIC_PHYSICS_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define COSMIC_PHYSICS_VERSION 4u
typedef struct CosmicPhysics CosmicPhysics;

enum CosmicPhysicsResult {
    COSMIC_PHYSICS_OK = 0,
    COSMIC_PHYSICS_ARGUMENT = 1,
    COSMIC_PHYSICS_STALE = 2,
    COSMIC_PHYSICS_CAPACITY = 3,
    COSMIC_PHYSICS_FAILED = 4,
    COSMIC_PHYSICS_CLOSED = 5
};

typedef struct CosmicQuaternion { float x, y, z, w; } CosmicQuaternion;

typedef struct CosmicPhysicsSettings {
    uint32_t version;
    uint32_t workers;           // includes caller
    uint32_t steps;             // collision substeps per fixed tick
    uint32_t maxPairs;          // solver pair cache and retained resting pair capacity
    uint32_t maxConstraints;
    uint32_t maxEvents;         // raw transitions and published events per tick
    uint32_t scratchBytes;      // fallbacks and high water mark are reported
    float deltaSeconds;
    CosmicVector3 gravity;
    uint32_t reserved;
} CosmicPhysicsSettings;

typedef struct CosmicBody {
    uint64_t object;            // stable nonzero scene ID, unique within this play
    uint32_t motion;
    uint32_t shape;
    uint32_t flags;
    uint32_t layer;             // 0..7
    uint32_t mask;              // each side must include the other's layer
    CosmicVector3 size;
    CosmicVector3 position;
    CosmicQuaternion rotation;
    CosmicVector3 linear;
    CosmicVector3 angular;
    float mass;                 // required for dynamics, zero otherwise
    float friction;
    float restitution;
    float linearDamping;
    float angularDamping;
    float gravityFactor;
    uint32_t reserved;
} CosmicBody;

typedef struct CosmicPhysicsStamp {
    uint64_t world;
    uint64_t tick;
} CosmicPhysicsStamp;

typedef struct CosmicPhysicsFrame {
    CosmicPhysicsStamp stamp;
    uint32_t bodies;
    uint32_t active;
    uint32_t events;
    uint32_t scratchPeak;
    uint64_t scratchFallbacks;
    uint64_t bufferFallbacks;  // cumulative general heap requests during simulation
    uint32_t suspended;        // slots outside simulation and queries
    uint32_t membershipChanges;// successful suspensions and resumptions this tick
} CosmicPhysicsFrame;

typedef struct CosmicBodyPose {
    uint64_t object;
    CosmicVector3 position;
    CosmicQuaternion rotation;
    CosmicVector3 linear;
    CosmicVector3 angular;
    uint16_t active;            // awake and moving or ready for integration
    uint16_t suspended;         // excluded from integration, collisions and queries
} CosmicBodyPose;

enum CosmicPhysicsOp {
    COSMIC_FORCE = 1,
    COSMIC_IMPULSE = 2,
    COSMIC_TORQUE = 3,
    COSMIC_ANGULAR_IMPULSE = 4,
    COSMIC_LINEAR_VELOCITY = 5,
    COSMIC_ANGULAR_VELOCITY = 6,
    COSMIC_KINEMATIC_TARGET = 7,
    COSMIC_SUSPEND = 8,          // leave the broad phase and park at a pose
    COSMIC_RESUME = 9            // reinsert a suspended slot at rest at a pose
};

typedef struct CosmicPhysicsCommand {
    uint32_t slot;              // index in this world's original body array
    uint32_t op;
    CosmicVector3 value;        // world vector or target position
    CosmicQuaternion rotation;  // orientation for kinematic targets, suspension and resumption
} CosmicPhysicsCommand;

// Sleeping pairs remain in contact. Suspending either member ends
// the contact. Waking a resting pair alone does
// not report a fresh collision. Solids use the solver's contact margin.
enum CosmicContactTransition { COSMIC_CONTACT_ADDED = 1, COSMIC_CONTACT_REMOVED = 2 };
typedef struct CosmicContact {
    uint64_t first, second;     // ordered scene IDs
    uint32_t transition;
    uint32_t sensor;
    CosmicVector3 normal;       // from first to second for Added
    CosmicVector3 point;        // representative point for Added
} CosmicContact;

typedef struct CosmicRay {
    CosmicVector3 origin;
    CosmicVector3 displacement; // finite nonzero segment
    uint64_t ignore;           // optional scene ID
    uint32_t mask;
    uint32_t includeSensors;
} CosmicRay;

typedef struct CosmicRayHit {
    uint64_t object;           // zero for a miss
    float fraction;
    CosmicVector3 point;
    CosmicVector3 normal;       // zero if the origin is inside the shape
    uint32_t sensor;
} CosmicRayHit;

// Predict one fixed tick of an upright, Y-up capsule. The position is
// the midpoint between its two cap centres. Velocity includes any gravity,
// jump and platform motion requested by the caller, in metres per second.
typedef struct CosmicCapsuleMove {
    uint64_t ignore;
    CosmicVector3 position;
    uint32_t mask;
    CosmicVector3 velocity;
    float radius;
    float halfCylinderLength;
    float slopeDegrees;
    float stepUp;
    float snapDown;
} CosmicCapsuleMove;

enum CosmicSupport {
    COSMIC_NO_SUPPORT = 0,
    COSMIC_FLOOR = 1,
    COSMIC_STEEP = 2,
    COSMIC_TOUCHING = 3
};

typedef struct CosmicCapsuleResult {
    uint64_t surface;              // zero when in air
    CosmicVector3 position;       // proposed capsule centre
    uint32_t support;             // CosmicSupport
    CosmicVector3 point;          // world contact point
    uint32_t ceiling;             // hit an overhead surface during the move
    CosmicVector3 normal;
    uint32_t reserved;
    CosmicVector3 surfaceVelocity;
    uint32_t reserved2;
} CosmicCapsuleResult;

// Cast a convex primitive at a fixed orientation. An exactly zero
// displacement asks which bodies overlap the starting shape. Dimensions
// and axes match CosmicRigidBody. Layer and sensor filters match rays.
typedef struct CosmicShapeQuery {
    uint64_t ignore;
    CosmicVector3 origin;
    uint32_t shape;
    CosmicVector3 size;
    uint32_t mask;
    CosmicQuaternion rotation;
    CosmicVector3 displacement;
    uint32_t includeSensors;
} CosmicShapeQuery;

typedef struct CosmicShapeHit {
    uint64_t object;            // zero for a miss
    CosmicVector3 point;        // world point on the body that was hit
    float fraction;             // fraction of travel, zero for an initial overlap
    CosmicVector3 normal;       // from that body toward the query, zero when undefined
    float depth;                // initial penetration in metres, otherwise zero
    uint32_t sensor;
    uint32_t reserved;
} CosmicShapeHit;

COSMIC_PHYSICS_API uint32_t cosmic_physics_version(void);
// Thread-local explanation of the last failed call. Copy it before
// another call from this thread. No exceptions cross this boundary.
COSMIC_PHYSICS_API const char* cosmic_physics_error(void);
// Zero when the failure has no unique scene object. A rejected command
// also reports its zero-based position in the batch, otherwise UINT32_MAX.
COSMIC_PHYSICS_API uint64_t cosmic_physics_error_object(void);
COSMIC_PHYSICS_API uint32_t cosmic_physics_error_command(void);

// A world reserves its body slots from open to close. Membership in
// the collision world can change on a fixed tick. Body IDs and slots
// stay valid, and every pose page remains in original array order.
// Different worlds can run concurrently. Calls on one world serialize,
// and the last owner must exclude all operations before closing it.
COSMIC_PHYSICS_API int32_t cosmic_physics_open(const CosmicPhysicsSettings* settings, const CosmicBody* bodies,
                                               uint32_t count, CosmicPhysics** world, CosmicPhysicsFrame* initial);
COSMIC_PHYSICS_API void cosmic_physics_close(CosmicPhysics* world);

// Validate the entire command batch before applying any of it. Forces
// and impulses apply at the centre of mass. Kinematics hold their pose
// unless given a target. A successful step advances exactly one tick.
// Suspend or resume must be the first command on the slot. Supply a
// world position and a unit quaternion. Both reset motion. Suspension
// excludes every later command on the slot this tick. Resumed dynamics
// accept subsequent forces, impulses and velocities. A resumed kinematic
// accepts a movement target starting on the next tick.
// Argument or stale errors permit a retry. A solver failure or an event
// overrun ends the world. Discard it rather than publishing partial poses.
COSMIC_PHYSICS_API int32_t cosmic_physics_step(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                               const CosmicPhysicsCommand* commands, uint32_t count,
                                               CosmicBodyPose* poses, uint32_t capacity, CosmicPhysicsFrame* frame);
// For callers retaining the previous pose table. Initialize it once
// with cosmic_physics_poses and keep it synchronized with expected.
// Both arrays have capacity entries, at least the registered population.
// On success poses[updated[i]] is fresh for 0 <= i < *updateCount.
// The slot numbers are strictly increasing. Moving bodies can appear
// even when their transform is unchanged. Every other slot is untouched.
// Keep all outputs disjoint. On failure no output is modified.
COSMIC_PHYSICS_API int32_t cosmic_physics_step_delta(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                     const CosmicPhysicsCommand* commands, uint32_t count,
                                                     CosmicBodyPose* poses, uint32_t* updated, uint32_t capacity,
                                                     uint32_t* updateCount, CosmicPhysicsFrame* frame);
COSMIC_PHYSICS_API int32_t cosmic_physics_poses(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                CosmicBodyPose* poses, uint32_t capacity);
COSMIC_PHYSICS_API int32_t cosmic_physics_contacts(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                   CosmicContact* contacts, uint32_t capacity);
COSMIC_PHYSICS_API int32_t cosmic_physics_ray(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                              const CosmicRay* ray, CosmicRayHit* hit);
// All queries see the same tick. The two arrays must be disjoint.
// Invalid arguments leave every output untouched. At most 65,536 rays.
COSMIC_PHYSICS_API int32_t cosmic_physics_rays(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                               const CosmicRay* rays, uint32_t count,
                                               CosmicRayHit* hits, uint32_t capacity);

// One closest hit per query, up to 65,536 queries. Initial overlaps
// take priority even when moving out of the obstacle. Sort by increasing
// fraction, decreasing depth and increasing persistent object ID.
// The same stamp applies to the whole batch. Invalid arguments leave
// all outputs untouched. Keep the input and output buffers disjoint.
COSMIC_PHYSICS_API int32_t cosmic_physics_query_shapes(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                       const CosmicShapeQuery* queries, uint32_t count,
                                                       CosmicShapeHit* hits, uint32_t capacity);
// One query, up to one hit per body in the same order as above. Write
// min(*total,capacity) hits and leave the rest untouched. The total
// includes omitted hits. A null buffer with capacity zero counts only.
// The query, output span and total must be disjoint.
COSMIC_PHYSICS_API int32_t cosmic_physics_query_all(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                   const CosmicShapeQuery* query, CosmicShapeHit* hits,
                                                   uint32_t capacity, uint32_t* total);

// A read-only move against solid static and kinematic bodies selected by
// the layer mask. Ignores dynamic bodies and sensors. No impulse, body
// registration or implicit time advance. Keep input and output disjoint.
// If a move visits more than 64 potential obstacles, fail with CAPACITY
// rather than returning a truncated contact set. Errors leave output intact.
COSMIC_PHYSICS_API int32_t cosmic_physics_test_move(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                                   const CosmicCapsuleMove* move, CosmicCapsuleResult* result);

#ifdef __cplusplus
}
#endif
