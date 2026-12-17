#include "ScratchArena.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <memory>
#include <new>
#include <stdexcept>

namespace cosmic {
namespace {
constexpr size_t pageAlignment = alignof(std::max_align_t);
}

ScratchArena::ScratchArena(size_t byteLimit, size_t cacheLimit, std::pmr::memory_resource* upstream)
    : budget(byteLimit), retention(std::min(byteLimit,cacheLimit)), source(upstream) {
    if (!source) throw std::invalid_argument("Missing scratch memory source");
}

ScratchArena::~ScratchArena() {
    assert(!counters.liveBlocks);
    (void)trim();
}

bool ScratchArena::trim() noexcept {
    if (pageUsers) return false;
    if (page) {
        source->deallocate(page,retention,pageAlignment);
        counters.reservedBytes-=retention;
        counters.cachedBytes=0;
        page=nullptr;
        offset=0;
    }
    return true;
}

void* ScratchArena::request(size_t bytes, size_t alignment) {
    if (bytes>budget-counters.reservedBytes) throw std::bad_alloc();
    auto* p=source->allocate(bytes,alignment);
    ++counters.upstreamAllocations;
    counters.reservedBytes+=bytes;
    counters.peakReserved=std::max(counters.peakReserved,counters.reservedBytes);
    return p;
}

void* ScratchArena::do_allocate(size_t bytes, size_t alignment) {
    bytes=std::max<size_t>(bytes,1);
    ++counters.requests;
    try {
        if (!std::has_single_bit(alignment)) throw std::bad_alloc();
        void* result=nullptr;
        // An optional idle page must never prevent an otherwise legal burst.
        if (bytes<=retention && alignment<=pageAlignment) {
            if (!page && retention<=budget-counters.reservedBytes) {
                page=static_cast<std::byte*>(request(retention,pageAlignment));
                counters.cachedBytes=retention;
            }
            if (page) {
                void* cursor=page+offset;
                size_t space=retention-offset;
                result=std::align(alignment,bytes,cursor,space);
                if (result) {
                    offset=retention-space+bytes;
                    ++pageUsers;
                }
            }
        }
        if (!result) {
            if (bytes>budget-counters.reservedBytes && bytes<=budget && !pageUsers) (void)trim();
            result=request(bytes,alignment);
        }
        ++counters.liveBlocks;
        counters.liveBytes+=bytes;
        counters.peakLive=std::max(counters.peakLive,counters.liveBytes);
        return result;
    } catch (...) {
        ++counters.failures;
        throw;
    }
}

void ScratchArena::do_deallocate(void* p, size_t bytes, size_t alignment) noexcept {
    bytes=std::max<size_t>(bytes,1);
    assert(counters.liveBlocks && bytes<=counters.liveBytes);
    --counters.liveBlocks;
    counters.liveBytes-=bytes;
    const auto address=reinterpret_cast<uintptr_t>(p);
    const auto base=reinterpret_cast<uintptr_t>(page);
    if (page && address>=base && address-base<retention) {
        assert(pageUsers);
        if (!--pageUsers) offset=0;
    } else {
        source->deallocate(p,bytes,alignment);
        counters.reservedBytes-=bytes;
    }
}
} // namespace cosmic
