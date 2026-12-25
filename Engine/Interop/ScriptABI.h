#pragma once

#include <stdint.h>
#include "../Core/RigidBody.h"

// Shared by the headless tools and the game player. Check the version
// before reading any other fields. All storage belongs to the current
// invocation and expires as soon as the callback returns.
enum { COSMIC_SCRIPT_VERSION = 52 };
/* Returning this value from phase 1 requests one synchronous notification
   once the whole batch has been validated and applied. There is no
   notification on failure. All other nonzero returns are errors. */
enum { COSMIC_NOTIFY_COMMIT = 0x434d4954, COSMIC_COMMITTED = 3 };

typedef struct CosmicMatrix { float m[16]; } CosmicMatrix;
typedef struct CosmicInput { float horizontal, vertical; } CosmicInput;
typedef struct CosmicTickInput {
    CosmicInput move;
    uint64_t held, pulses;
} CosmicTickInput;
typedef struct CosmicRow {
    uint64_t id;
    CosmicMatrix local, world;
} CosmicRow;
// A script ID and a field ID form a persistent key. Only the native
// play driver assigns a row to a reference. Text is borrowed UTF-8.
enum {
    COSMIC_BOOL = 1, COSMIC_INT = 2, COSMIC_FLOAT = 3, COSMIC_VECTOR3 = 4,
    COSMIC_REFERENCE = 5, COSMIC_TEXT = 6, COSMIC_DRAFT_REFERENCE = 7
};
typedef struct CosmicField {
    uint64_t script;
    uint32_t id, kind;
    union {
        int32_t integer; /* Boolean 0 or 1, int32 value or draft index. */
        float numbers[3];
        struct { uint64_t id; uint32_t row; } reference;
        struct { const char* data; uint32_t size; } text;
    } value;
} CosmicField;
/* At most 64 saved overrides per script. Include parentage in the
   binding so root checks do not add any traffic to transform rows. */
typedef struct CosmicBinding { uint64_t script; uint32_t row; uint16_t fieldCount, parented; } CosmicBinding;
/* Write only on the dispatch thread before this callback returns.
   The host resolves the source from the current binding. UINT32_MAX is
   reserved for failures outside a specific component. A physics error
   on an authored body may use COSMIC_BODY_SOURCE | row. No pointer is kept. */
#define COSMIC_BODY_SOURCE UINT32_C(0x80000000)
enum { COSMIC_LOG_INFO = 0, COSMIC_LOG_WARNING = 1, COSMIC_LOG_ERROR = 2 };
enum { COSMIC_LOG_GENERAL = 0, COSMIC_LOG_BIND, COSMIC_LOG_START, COSMIC_LOG_READY,
       COSMIC_LOG_FIXED, COSMIC_LOG_STOP, COSMIC_LOG_DISPOSE, COSMIC_LOG_COMMIT,
       COSMIC_LOG_PHYSICS, COSMIC_LOG_AFTER_PHYSICS, COSMIC_LOG_GAME_UI };
enum { COSMIC_LOG_TRUNCATED = 1, COSMIC_LOG_FAILURE = 2 };
enum { COSMIC_LOG_CATEGORY = 48, COSMIC_LOG_MESSAGE = 512 };
typedef int32_t (*CosmicWriteLog)(void* context, uint32_t binding, uint32_t phase, uint32_t severity,
                                  const char* message, uint32_t bytes, uint32_t flags);
typedef struct CosmicJournal { void* context; CosmicWriteLog write; } CosmicJournal;
typedef struct CosmicInitialBody {
    uint32_t row, reserved;
    CosmicRigidBody settings;
} CosmicInitialBody;
/* Optional fixed-tick write tracking. When offered at start,
   rows is the writable prefix, words is NULL and
   enabled is zero. Keep zero for full scanning, or choose one mode below.

   In phase 1, each enabled mode borrows ceil(rows / 64) cleared words.
   For every changed body-only local, mark bit (row % 64) in words[row / 64].
   COSMIC_TRACK_BODIES checks every script owner unconditionally.
   COSMIC_TRACK_POOLS checks ordinary scripts and requires marking ALL
   scripted rows of each active or transitioning instance, including
   children with unchanged locals. Only available with a spawn table.

   COSMIC_TRACK_SCRIPTS requires marking a row before granting writable
   access to its local or changing localVisible. The host tracks inherited
   changes to world matrices and visibility. Only available in the absence
   of both initial bodies and a spawn table.

   Keep id, world, hidden and the descriptor read-only on fixed ticks.
   Do not set tail bits or write beyond the prefix. Unmarked rows may be
   reused on the next tick. Read-only references are refreshed each tick.
   Stop and post-commit never carry this descriptor. */
enum { COSMIC_TRACK_BODIES=1u, COSMIC_TRACK_POOLS=2u, COSMIC_TRACK_SCRIPTS=3u };
typedef struct CosmicRowUpdates {
    uint64_t* words;
    uint32_t rows, enabled;
} CosmicRowUpdates;

/* Options for phase 0. All flags default to zero. A dispatcher
   that sets COSMIC_START_WRITES must first mark each startup local or
   visibility write, including changes in OnReady. Words, when offered,
   contains ceil(rows/64) cleared words for the writable prefix only.
   The flags are independent of fixed-step tracking. Do not retain or
   replace the pointers, change rows or set tail bits.

   COSMIC_STOP_HEADER opts into a phase 2 callback carrying the clock,
   generation and journal only. No flags take effect on callback failure.
   Stop can still report failures by the original script binding index.

   COSMIC_EVERY_COMMIT requests one committed header on each successful
   fixed tick, including levels without any scripted objects. Returning
   COSMIC_NOTIFY_COMMIT on the same tick still yields a single header.

   COSMIC_IDLE_FIXED allows a host to omit phase 1 on unobserved ticks.
   The caller promises no fixed-step work, side effects or required input.
   Requires COSMIC_STOP_HEADER and no bodies, pools or COSMIC_EVERY_COMMIT.
   Profiling and detailed tracing can still request individual callbacks.
   Only set optional flags returned by cosmic_script_options when present. */
enum { COSMIC_START_WRITES=1u, COSMIC_STOP_HEADER=2u, COSMIC_EVERY_COMMIT=4u, COSMIC_IDLE_FIXED=8u };
typedef struct CosmicStartup {
    uint64_t* words;
    uint32_t rows, flags;
} CosmicStartup;

/* Optional profiling. The host supplies a cleared record on fixed ticks
   only. The dispatcher can fill it synchronously. In Scripts mode it can
   also report the slowest callback and the largest managed allocation.
   Neither the timings nor the attributions can influence simulation. */
enum { COSMIC_PROFILE_OFF, COSMIC_PROFILE_PHASES, COSMIC_PROFILE_SCRIPTS };
enum { COSMIC_PROFILE_MANAGED = 1u, COSMIC_PROFILE_SOLVER = 2u };
typedef struct CosmicCallbackMetrics {
    uint64_t fixedNs, physicsNs, afterNs, managedBytes;
    uint64_t slowObject, slowScript, slowNs;
    uint64_t heapObject, heapScript, heapBytes;
    uint32_t slowPhase, heapPhase, flags, bodies;
    uint32_t active, suspended, commands, events, membership, scratch;
} CosmicCallbackMetrics;

/* The four native durations are consecutive. The managed phases above
   are included in dispatchNs. A failed stage can have a partial result. */
enum { COSMIC_STAGE_COMPLETE, COSMIC_STAGE_PREPARE, COSMIC_STAGE_DISPATCH,
       COSMIC_STAGE_COMMIT, COSMIC_STAGE_CHECKPOINT };
typedef struct CosmicTickSample {
    uint64_t sequence, generation, tick;
    uint64_t prepareNs, dispatchNs, commitNs, checkpointNs;
    uint32_t mode, failedStage, bindings, rows, changes, sparse;
    CosmicCallbackMetrics callbacks;
} CosmicTickSample;

/* The host supplies one entry per transform row. hidden is read-only,
   sampled before dispatch. A script owner may set its own local visibility
   to 0 or 1. Other references are read-only. Visibility never changes
   the pose, the physics world or whether a component runs. */
enum { COSMIC_HIDDEN_SELF=1u, COSMIC_HIDDEN_ANCESTOR=2u };
typedef struct CosmicRowVisibility { uint8_t hidden, localVisible; } CosmicRowVisibility;

/* Before Play, one rule per registered pool script, in increasing script
   ID order. Capacity counts whole copies including the authored template.
   A nonzero capacityField names a positive integer override on each root.
   Zero preserves the original constant-capacity rule and ABI layout.
   Rule storage is borrowed only while opening the play session. */
typedef struct CosmicPoolRule {
    uint64_t script;
    uint32_t capacity, capacityField;
} CosmicPoolRule;

/* Phase 0 only. Instances are sorted first by prototype object ID and
   then by zero-based ordinal. Each rootRow indexes rows. Each dispatch
   row is either a member of one instance or has membership UINT32_MAX.
   Copy this data during startup. It does not survive the callback. */
typedef struct CosmicSpawnEntry {
    uint64_t prototype;
    uint32_t rootRow, ordinal;
} CosmicSpawnEntry;
typedef struct CosmicSpawnTable {
    const CosmicSpawnEntry* entries;
    const uint32_t* membership;
    uint32_t count, reserved;
} CosmicSpawnTable;

/* Borrowed immutable startup data for a prepared level. This view
   has no callback, mutable update mask, scheduler or world owner.
   All pointers expire on activation or closing the level. */
typedef struct CosmicLevelInputs {
    uint64_t generation;
    const CosmicRow* rows;
    const CosmicRowVisibility* visibility;
    const CosmicBinding* bindings;
    const CosmicField* fields;
    const CosmicInitialBody* bodies;
    const CosmicScenePhysics* physics;
    CosmicSpawnTable spawns;
    uint32_t rowCount, bindingCount, fieldCount, bodyCount, trackedRows, reserved;
} CosmicLevelInputs;

typedef struct CosmicCall {
    uint32_t version, phase; /* start=0, fixed update=1, stop=2, committed=3 */
    /* Phase 3 carries only the header, generation and clock. All counts
       are zero and all pointers are NULL. No further edits are allowed. */
    uint64_t generation, tick;
    double seconds, delta;
    uint32_t rowCount, bindingCount;
    CosmicRow* rows;
    /* Ascending owner ID, then authored script attachment order. */
    const CosmicBinding* bindings;
    CosmicInput input;
    /* Phase 0 only, grouped in binding order. Extra rows referred to by
       fields are readable. Only script and body rows can commit a pose. */
    const CosmicField* fields;
    uint32_t fieldCount, reserved;
    /* Action IDs 1..64 occupy bits 0..63. Both edges can appear on one tick. */
    uint64_t held, pressed, released;
    CosmicJournal journal; /* Optional. The two pointers are both null if unavailable. */
    /* Authored bodies in increasing object ID order, phase 0 only.
       Copy these definitions. Each associated row lives for the play. */
    const CosmicInitialBody* bodies;
    uint32_t bodyCount, reservedBodies;
    // Phase 0 only. Borrowed for this call. NULL leaves configuration to the game.
    const CosmicScenePhysics* physics;
    CosmicRowUpdates* updates;
    /* The optional profile destination is borrowed only for phase 1.
       No other phase can read or retain it. */
    CosmicCallbackMetrics* metrics;
    uint32_t profileMode, reservedProfile;
    CosmicRowVisibility* visibility; /* Phase 0 and 1 only. */
    const CosmicSpawnTable* spawns; /* NULL without reserved branches. */
    CosmicStartup* startup; /* Phase 0 only. */
} CosmicCall;
typedef int32_t (*CosmicDispatch)(void* context, const CosmicCall* call);
