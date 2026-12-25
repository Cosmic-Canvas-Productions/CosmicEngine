#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t width, height, precision;
} CosmicJpegInfo;

// With no output, reads just the header. For a full decode the caller
// supplies the dimensions, precision and exact byte count from inspection.
int cosmic_jpeg_read(const uint8_t* source, size_t size, CosmicJpegInfo* info,
                     void* rgba, size_t bytes, const void* stop);
void* cosmic_jpeg_allocate(size_t size);
void cosmic_jpeg_release(void* memory);
int cosmic_jpeg_stopped(const void* stop);

#ifdef __cplusplus
}
#endif
