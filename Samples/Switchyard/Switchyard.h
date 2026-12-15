#pragma once
#include <stdint.h>

#if defined(SY_STATIC)
# define SY_API
#elif defined(_WIN32)
# if defined(SY_EXPORTS)
#  define SY_API __declspec(dllexport)
# else
#  define SY_API __declspec(dllimport)
# endif
#else
# define SY_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// One session per play world. The owner serializes calls on that session.
// Separately owned sessions can run concurrently. No ECS handles cross
// this boundary. A render proxy is identified by its slot AND actor ID.
enum { SY_VERSION = 1, SY_CARS = 12, SY_SLOTS = 12 };
enum { SY_WAITING = 0, SY_RUNNING = 1, SY_COMPLETE = 2 };
enum { SY_UP = 1, SY_CENTER = 2, SY_DOWN = 3 };
enum { SY_START = 1, SY_RESET = 2 };
enum { SY_OK = 0, SY_INVALID = 1, SY_STALE = 2, SY_FAILED = 3 };

typedef struct SySession SySession;
typedef struct SyCheckpoint {
    uint64_t tick, first;
    uint32_t version, period, pattern, elapsed, gate, routes;
} SyCheckpoint;
typedef struct SyCart {
    uint64_t actor;
    uint32_t age, route;
} SyCart;
typedef struct SyFrame {
    SyCheckpoint state;
    uint32_t phase, delivered, matched, score, next, countdown;
    SyCart carts[SY_SLOTS];
} SyFrame;

// Period is a number of 120 Hz ticks between shipments, in [60, 300].
// Pattern selects one of six manifests. Gate 1..3 means up, center, down.
// Start and reset are press events. A reset always wins on the same tick.
SY_API uint32_t sy_version(void);
SY_API uint32_t sy_open(uint32_t period, uint32_t pattern, SySession** out, SyFrame* frame);
SY_API uint32_t sy_restore(const SyCheckpoint* state, SySession** out, SyFrame* frame);
SY_API uint32_t sy_step(SySession* game, uint64_t nextTick, uint32_t gate, uint32_t pressed, SyFrame* frame);
SY_API void sy_close(SySession* game);

#ifdef __cplusplus
}
#endif
