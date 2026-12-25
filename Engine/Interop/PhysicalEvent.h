#pragma once

#include <stdint.h>

// Event boundary shared by interactive Player and Studio. A text pointer is
// valid only for the callback. Keep the compact tick and script ABI unchanged.
enum CosmicPhysicalKind {
    CosmicEventCancel, CosmicEventConnect, CosmicEventDisconnect, CosmicEventPadButton, CosmicEventPadAxis,
    CosmicEventKey, CosmicEventButton, CosmicEventMotion, CosmicEventWheel, CosmicEventText, CosmicEventPause
};

typedef struct CosmicPhysicalEvent {
    uint32_t kind, device, code;
    int32_t value;
    float x, y, dx, dy;
    uint32_t width, height;
    const char* text;
} CosmicPhysicalEvent;
#ifdef __cplusplus
static_assert(sizeof(CosmicPhysicalEvent)==48);
#endif
