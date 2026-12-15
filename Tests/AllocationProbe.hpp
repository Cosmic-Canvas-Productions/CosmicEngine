#pragma once

// Include in exactly one translation unit per test executable.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#ifdef _WIN32
#include <malloc.h>
#endif

// Test executable only. Account for ordinary, array and over-aligned C++
// allocations on all threads, including jobs and callable wrappers outside
// a tracked PMR resource. The engine libraries keep the normal allocator.
namespace {
std::atomic_bool watching{};
std::atomic_uint64_t allocations{}, bytes{};
thread_local size_t failAfter = SIZE_MAX;

void* allocate(size_t size, size_t alignment = 0) {
    if (!size) size = 1;
    // Checked iterators allocate small proxies from noexcept constructors.
    // Limit injection to payloads in those builds. Release covers all sizes.
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL
    constexpr size_t minimum = 64;
#else
    constexpr size_t minimum = 1;
#endif
    if (size >= minimum && failAfter != SIZE_MAX) {
        if (failAfter == 0) {
            failAfter = SIZE_MAX;
            throw std::bad_alloc();
        }
        --failAfter;
    }
    for (;;) {
        void* result{};
        if (!alignment) result = std::malloc(size);
#ifdef _WIN32
        else result = _aligned_malloc(size,alignment);
#else
        else if (size <= std::numeric_limits<size_t>::max()-(alignment-1))
            result = std::aligned_alloc(alignment,(size+alignment-1)&~(alignment-1));
#endif
        if (result) {
            if (watching.load(std::memory_order_relaxed)) {
                allocations.fetch_add(1,std::memory_order_relaxed);
                bytes.fetch_add(size,std::memory_order_relaxed);
            }
            return result;
        }
        const auto handler = std::get_new_handler();
        if (!handler) throw std::bad_alloc();
        handler();
    }
}

void freeAligned(void* ptr) noexcept {
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}
} // namespace

void* operator new(size_t size) { return allocate(size); }
void* operator new[](size_t size) { return allocate(size); }
void* operator new(size_t size, std::align_val_t align) { return allocate(size,size_t(align)); }
void* operator new[](size_t size, std::align_val_t align) { return allocate(size,size_t(align)); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete(void* ptr, size_t, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete[](void* ptr, size_t, std::align_val_t) noexcept { freeAligned(ptr); }
