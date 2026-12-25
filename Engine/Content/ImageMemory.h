#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Private C entry points shared by the C and C++ texture codecs.
void* cosmic_image_allocate(size_t size);
void* cosmic_image_zeros(size_t count,size_t size);
void* cosmic_image_resize(void* data,size_t size);
void cosmic_image_free(void* data);

#ifdef __cplusplus
}
#endif
