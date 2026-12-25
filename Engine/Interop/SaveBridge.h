#pragma once

#include "Runtime.h"

// Separate version for the save bridge. No runtime or script handles are
// required. Calls may run on worker threads. Keep buffers alive for a call
// and pass disjoint ranges except for the documented in-place packing.
enum {
    COSMIC_SAVE_API=1, COSMIC_SAVE_OK=0, COSMIC_SAVE_INVALID=1, COSMIC_SAVE_BUSY=2,
    COSMIC_SAVE_STALE=3, COSMIC_SAVE_CORRUPT=4, COSMIC_SAVE_INCOMPATIBLE=5,
    COSMIC_SAVE_LAYOUT=6, COSMIC_SAVE_LIMIT=7, COSMIC_SAVE_CANCELLED=8,
    COSMIC_SAVE_IO=9, COSMIC_SAVE_MEMORY=10, COSMIC_SAVE_INTERNAL=11
};

typedef struct CosmicSaveImage CosmicSaveImage;
typedef struct CosmicSaveJob CosmicSaveJob;
typedef struct CosmicSaveTarget {
    uint8_t game[16]; // UUID bytes in network order
    uint32_t slot, maxRecords, maxBytes, reserved;
} CosmicSaveTarget;

typedef struct CosmicSaveRevision {
    uint64_t latest, selected;
    uint8_t digest[32];
} CosmicSaveRevision;

typedef struct CosmicSaveSummary {
    CosmicSaveRevision revision;
    uint64_t tick;
    uint32_t records, payload;
} CosmicSaveSummary;

typedef struct CosmicSaveReceipt {
    CosmicSaveRevision revision;
    uint32_t syncPending, cleanupPending;
} CosmicSaveReceipt;

typedef struct CosmicSaveRecord {
    uint64_t type, owner;
    uint32_t version, offset, length, reserved;
} CosmicSaveRecord;

#ifdef __cplusplus
extern "C" {
#endif

COSMIC_API uint32_t cosmic_save_api(void);
// Error text belongs to this thread until the next failure.
COSMIC_API const char* cosmic_save_error(void);
// A job is optional. Cancellation may run concurrently with a read or
// commit. Release it only after both the operation and cancellation end.
COSMIC_API int32_t cosmic_save_job(CosmicSaveJob** job);
COSMIC_API void cosmic_save_cancel(CosmicSaveJob* job);
COSMIC_API void cosmic_save_end(CosmicSaveJob* job);

// The root is an existing trusted local directory in null-terminated UTF-8.
// An absent slot returns success, a zero summary and a null image.
COSMIC_API int32_t cosmic_save_read(const char* root,const CosmicSaveTarget* target,
    const CosmicSaveJob* job,CosmicSaveSummary* summary,CosmicSaveImage** image);
COSMIC_API int32_t cosmic_save_copy(const CosmicSaveImage* image,
    CosmicSaveRecord* rows,uint32_t count,uint8_t* data,uint32_t payload);
COSMIC_API void cosmic_save_close(CosmicSaveImage* image);

// Get the first payload byte and total allocation including the checksum.
// Put records in (type,owner) order with contiguous payload. Row offsets
// start at zero relative to the payload. On commit the header, directory
// and checksum are filled in place. The payload is never modified.
COSMIC_API int32_t cosmic_save_layout(uint32_t count,uint32_t payload,uint32_t* start,uint32_t* total);
// Portable archives use the same validated format. Packing produces a detached
// image with serial 1. Unpacking never grants the source revision write access.
COSMIC_API int32_t cosmic_save_pack(const CosmicSaveTarget* target,uint64_t tick,
    const CosmicSaveRecord* rows,uint32_t count,uint8_t* buffer,uint32_t total);
COSMIC_API int32_t cosmic_save_unpack(const CosmicSaveTarget* target,const uint8_t* data,uint32_t total,
    CosmicSaveRecord* rows,uint32_t capacity,CosmicSaveSummary* summary);
COSMIC_API int32_t cosmic_save_commit(const char* root,const CosmicSaveTarget* target,
    const CosmicSaveJob* job,const CosmicSaveRevision* expected,uint64_t tick,
    const CosmicSaveRecord* rows,uint32_t count,uint8_t* buffer,uint32_t total,CosmicSaveReceipt* receipt);

#ifdef __cplusplus
}
#endif
