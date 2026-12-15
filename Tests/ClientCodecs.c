// A game is free to compile its own third-party code. Regular public
// names here must link alongside the engine's private codec versions.
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>
#include <blake3.h>

void client_digest(const void* data, size_t size, uint8_t* output) {
    blake3_hasher h;
    blake3_hasher_init(&h);
    blake3_hasher_update(&h,data,size);
    blake3_hasher_finalize(&h,output,BLAKE3_OUT_LEN);
}

