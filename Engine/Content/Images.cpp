#include "Images.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>

namespace {
// Both codecs are synchronous. stb_image's allocation hooks take no
// context, so install one for just this decode on the current thread.
// The arena owns all scratch still outstanding on an early error,
// including a failed realloc.
struct ImageArena {
    struct alignas(16) Block {
        Block *previous, *next;
        size_t bytes;
    };
    static thread_local ImageArena* current;
    ImageArena* saved = current;
    std::pmr::memory_resource& resource;
    Block* head{};
    bool exhausted{};

    explicit ImageArena(std::pmr::memory_resource& scratch) : resource(scratch) { current = this; }
    ImageArena(const ImageArena&) = delete;
    ~ImageArena() {
        while (head) release(head+1);
        current = saved;
    }

    void* allocate(size_t size) noexcept {
        if (size > 512u*1024u*1024u) {
            exhausted = true;
            return nullptr;
        }
        try {
            const size_t bytes = sizeof(Block)+size;
            auto* next = new (resource.allocate(bytes,alignof(Block))) Block{nullptr,head,bytes};
            if (head) head->previous = next;
            head = next;
            return next+1;
        } catch (...) {
            exhausted = true;
            return nullptr;
        }
    }

    // The resizer's separate-allocation path can traverse unfinished
    // sampler tables when a later allocation returns null. Compile it
    // with internal C++ linkage and unwind directly to this arena.
    // stb_image's C API above keeps its usual null-on-failure contract.
    void* allocateSampler(size_t size) {
        if (auto* ptr = allocate(size)) return ptr;
        throw std::bad_alloc();
    }

    void release(void* ptr) noexcept {
        if (!ptr) return;
        auto* block = static_cast<Block*>(ptr)-1;
        if (block->previous) block->previous->next = block->next;
        else head = block->next;
        if (block->next) block->next->previous = block->previous;
        resource.deallocate(block,block->bytes,alignof(Block));
    }

    void* resize(void* data, size_t size) noexcept {
        auto* result = allocate(size);
        if (data && result) {
            const auto used = (static_cast<Block*>(data)-1)->bytes-sizeof(Block);
            std::memcpy(result,data,std::min(used,size));
            release(data);
        }
        return result;
    }

    void check(bool valid, const char* message, const std::stop_token& stop) const {
        if (stop.stop_requested()) throw std::runtime_error("Image import cancelled");
        if (exhausted) throw std::bad_alloc();
        if (!valid) throw std::invalid_argument(message);
    }
};
thread_local ImageArena* ImageArena::current{};
} // namespace

#define STBI_MALLOC(n) ImageArena::current->allocate(n)
#define STBI_REALLOC(p,n) ImageArena::current->resize(p,n)
#define STBI_FREE(p) ImageArena::current->release(p)
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 16384
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STBIR_MALLOC(n,context) ImageArena::current->allocateSampler(n)
#define STBIR_FREE(p,context) ImageArena::current->release(p)
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

namespace cosmic::content::detail {
void decodeTexture(std::span<const uint8_t> source, std::span<uint8_t> rgba, uint32_t side,
                   bool color, bool coverage, std::pmr::memory_resource& scratch, std::stop_token stop) {
    ImageArena arena(scratch);
    arena.check(!source.empty() && source.size() <= INT32_MAX && side && side <= STBI_MAX_DIMENSIONS &&
                rgba.size() == size_t(side)*side*4,"Incorrect image dimensions",stop);
    int width{}, height{}, channels{};
    arena.check(stbi_info_from_memory(source.data(),int(source.size()),&width,&height,&channels) &&
                width > 0 && height > 0 && uint64_t(width)*height <= 64u*1024u*1024u,
                "Invalid or oversized texture dimensions",stop);
    const int expectedW = width, expectedH = height;
    auto* image = stbi_load_from_memory(source.data(),int(source.size()),&width,&height,&channels,4);
    arena.check(image && width == expectedW && height == expectedH,"Cannot decode texture",stop);
    if (width == int(side) && height == int(side)) {
        std::memcpy(rgba.data(),image,rgba.size());
    } else {
        const auto format = color ? STBIR_TYPE_UINT8_SRGB : STBIR_TYPE_UINT8;
        const auto layout = coverage ? STBIR_RGBA : STBIR_RGBA_NO_AW;
        arena.check(stbir_resize(image,width,height,0,rgba.data(),int(side),int(side),0,
                                 layout,format,STBIR_EDGE_WRAP,STBIR_FILTER_DEFAULT) != nullptr,
                    "Cannot filter texture",stop);
    }
    stbi_image_free(image);
}
} // namespace cosmic::content::detail

