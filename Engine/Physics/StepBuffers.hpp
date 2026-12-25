#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Collision/BroadPhase/QuadTree.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
#define COSMIC_STEP_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define COSMIC_STEP_ASAN 1
#endif
#endif
#ifdef COSMIC_STEP_ASAN
#include <sanitizer/asan_interface.h>
#endif

namespace cosmic::physics {

// The broad phase uses the general allocator independently of TempAllocator.
// Reserve its long-lived node pages separately from the transient arrays of
// node IDs and centres. A caller may free outside Update on another thread.
class StepBuffers {
    static constexpr size_t alignment = 64;
    static constexpr size_t normal = std::max<size_t>(16, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
    static constexpr uint32_t nodesPerPage = 256;
    static constexpr size_t pageBytes = nodesPerPage * JPH::QuadTree::Allocator::ObjectStorageSize;
    static_assert(JPH_CACHE_LINE_SIZE==alignment && pageBytes==32768);

    // Same upper bound as BroadPhaseQuadTree::Init in pinned Jolt 5.7.
    // Old and new trees coexist during a rebuild. A changing partition can
    // require pages that the initial OptimizeBroadPhase() did not touch.
    static constexpr uint32_t pageLimit(uint32_t bodies) {
        const uint32_t leaves = (std::max(bodies,16u)+1)/2;
        const uint32_t nodes = 2*(leaves+(leaves+2)/3);
        return (nodes+nodesPerPage-1)/nodesPerPage;
    }

    using Deleter = void(*)(void*,void*) noexcept;
    struct Header {
        void* owner;
        Deleter dispose;
    };
    static_assert(sizeof(Header) <= alignment && sizeof(Header) <= normal);

    static inline JPH::AlignedAllocateFunction upstream{};
    static inline JPH::AlignedFreeFunction release{};
    struct Block;
    struct Active { StepBuffers* owner; bool updating; Block* local{}; uint32_t count{}; };
    static inline thread_local Active current{};

    struct Block {
        std::atomic_flag leased{};
        size_t capacity{};
        void* payload{};

        static constexpr size_t extent(size_t size) { return (size + 7) & ~size_t{7}; }

        static constexpr size_t bytes(size_t size) { return extent(size) + alignment - 1 + sizeof(Header); }

        void bind(std::byte* base, size_t size) noexcept {
            capacity = size;
            payload = base + sizeof(Header);
            size_t available = bytes(size) - sizeof(Header);
            [[maybe_unused]] const auto aligned = std::align(alignment,extent(size),payload,available);
            assert(aligned);
#ifdef COSMIC_STEP_ASAN
            __asan_poison_memory_region(payload,extent(capacity));
#endif
        }

        ~Block() {
            assert(!leased.test());
#ifdef COSMIC_STEP_ASAN
            if (payload) __asan_unpoison_memory_region(payload,extent(capacity));
#endif
        }

        void* reserve(size_t size) {
            if (size > capacity || leased.test_and_set(std::memory_order_acquire)) return nullptr;
#ifdef COSMIC_STEP_ASAN
            __asan_unpoison_memory_region(payload,size);
#endif
            return tag(payload,this,[](void* source,void*) noexcept {
                static_cast<Block*>(source)->giveBack();
            });
        }
        void giveBack() noexcept {
#ifdef COSMIC_STEP_ASAN
            __asan_poison_memory_region(payload,extent(capacity));
#endif
            leased.clear(std::memory_order_release);
        }
    };
    const uint32_t pageCount;
    std::unique_ptr<std::byte[]> arena;
    std::unique_ptr<Block[]> pages;
    Block small, large;
    std::atomic<uint32_t> nextPage{};
    std::atomic<uint64_t> overflow{};

    void* nodePage() {
        const auto start = nextPage.fetch_add(1,std::memory_order_relaxed) % pageCount;
        for (uint32_t i=0; i<pageCount; ++i)
            if (auto* p = pages[(start+i)%pageCount].reserve(pageBytes)) return p;
        return nullptr;
    }

    static Header* header(void* payload) {
        return reinterpret_cast<Header*>(static_cast<std::byte*>(payload) - sizeof(Header));
    }
    static void* tag(void* payload, void* owner, Deleter dispose) {
        std::construct_at(header(payload),owner,dispose);
#ifdef COSMIC_STEP_ASAN
        __asan_poison_memory_region(header(payload),sizeof(Header));
#endif
        return payload;
    }
public:
    // Each world creates its rigid bodies once. Use fixed, contiguous
    // storage for that specific allocation and keep normal Jolt ownership
    // and destruction. The reservation only applies to the next synchronous
    // request. An unexpected layout goes to the ordinary allocator.
    class BodyStore {
        static constexpr size_t boundary = normal;
        size_t width{}, stride{}, length{}, remaining{};
        std::atomic_uint32_t outstanding{};
        std::unique_ptr<std::byte[]> storage;
        std::byte* next{};

        static void close(void* owner, [[maybe_unused]] void* pointer) noexcept {
            auto& store = *static_cast<BodyStore*>(owner);
#ifdef COSMIC_STEP_ASAN
            __asan_poison_memory_region(header(pointer),sizeof(Header)+store.width);
#endif
            [[maybe_unused]] const auto live = store.outstanding.fetch_sub(1,std::memory_order_relaxed);
            assert(live != 0);
        }

        static inline thread_local BodyStore* pending{};
    public:
        BodyStore() = default;
        BodyStore(const BodyStore&) = delete;
        BodyStore& operator=(const BodyStore&) = delete;
        ~BodyStore() {
            assert(!outstanding.load(std::memory_order_relaxed));
#ifdef COSMIC_STEP_ASAN
            if (storage) __asan_unpoison_memory_region(storage.get(),length);
#endif
        }

        void prepare(size_t count, size_t size) {
            assert(!storage);
            if (!count) return;
            if (size > SIZE_MAX - boundary - sizeof(Header)) throw std::bad_alloc();
            width = size;
            stride = (size + sizeof(Header) + boundary-1) & ~(boundary-1);
            if (count > (SIZE_MAX - boundary)/stride) throw std::bad_alloc();
            length = count*stride + boundary;
            storage = std::make_unique_for_overwrite<std::byte[]>(length);
            void* p = storage.get()+sizeof(Header);
            size_t available = length-sizeof(Header);
            next = static_cast<std::byte*>(std::align(boundary,width,p,available));
            assert(next);
            remaining=count;
#ifdef COSMIC_STEP_ASAN
            __asan_poison_memory_region(storage.get(),length);
#endif
        }

        static void* take(size_t size, size_t align) {
            if (!pending) return nullptr;
            auto& store=*std::exchange(pending,nullptr);
            if (align>boundary || size!=store.width || !store.remaining) return nullptr;
            auto* p=store.next;
            if (--store.remaining) store.next+=store.stride;
            store.outstanding.fetch_add(1,std::memory_order_relaxed);
#ifdef COSMIC_STEP_ASAN
            __asan_unpoison_memory_region(header(p),sizeof(Header)+size);
#endif
            return tag(p,&store,close);
        }

        class Scope {
            BodyStore* previous;
        public:
            explicit Scope(BodyStore& store) noexcept : previous(std::exchange(pending,&store)) {}
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;
            ~Scope() { pending=previous; }
        };

#ifdef COSMIC_PHYSICS_PROBE
        bool full() const noexcept { return remaining==0; }
        uint32_t live() const noexcept { return outstanding.load(std::memory_order_relaxed); }
#endif
    };

private:
    static void* allocate(size_t size, size_t align) {
        align = std::max(align,normal);
        size = std::max<size_t>(size,1);
        if (!std::has_single_bit(align) || size > std::numeric_limits<size_t>::max() - align)
            throw std::bad_alloc();
        if (auto* p = BodyStore::take(size,align)) return p;
        if (auto* owner = current.owner) {
            if (current.local && align<=alignment) {
                for (uint32_t i=0;i<current.count;++i)
                    if (auto* p = current.local[i].reserve(size)) return p;
            } else if (size==pageBytes && align==alignment) {
                if (auto* p = owner->nodePage()) return p;
            } else if (current.updating && align<=alignment) {
                if (auto* p = owner->small.reserve(size)) return p;
                if (auto* p = owner->large.reserve(size)) return p;
            }
            if (current.updating) owner->overflow.fetch_add(1,std::memory_order_relaxed);
        }
        auto* raw = static_cast<std::byte*>(upstream(size + align,align));
        if (!raw) throw std::bad_alloc();
        return tag(raw+align,raw,[](void* base,void*) noexcept { release(base); });
    }
    static void free(void* payload) noexcept {
        if (!payload) return;
#ifdef COSMIC_STEP_ASAN
        __asan_unpoison_memory_region(header(payload),sizeof(Header));
#endif
        const auto info = *header(payload);
        std::destroy_at(header(payload));
        info.dispose(info.owner,payload);
    }
    static void* resize(void* old, size_t before, size_t after) {
        auto* p = allocate(after,normal);
        if (old) std::memcpy(p,old,std::min(before,after));
        free(old);
        return p;
    }
public:
    explicit StepBuffers(uint32_t bodies) : StepBuffers(bodies,bodies) {}
    StepBuffers(uint32_t bodies, uint32_t capacity) : pageCount(pageLimit(capacity)) {
        assert(capacity >= bodies);
        // AddBodiesPrepare holds one LayerState per broad-phase layer
        // while it builds the centre array. In Jolt 5.7 each is a pair
        // of range pointers and a QuadTree::AddState. This storage and
        // the node ID array have disjoint lifetimes.
        struct Layer { JPH::BodyID* first, *last; JPH::QuadTree::AddState state; };
        const size_t ids = std::max<size_t>(2*sizeof(Layer),4ull*bodies);
        const size_t centers = std::max<size_t>(64,16ull*bodies);
        const size_t length = Block::bytes(ids)+Block::bytes(centers)+pageCount*Block::bytes(pageBytes);
        arena = std::make_unique_for_overwrite<std::byte[]>(length);
        pages = std::make_unique<Block[]>(pageCount);
        auto* next = arena.get();
        small.bind(next,ids);
        next += Block::bytes(ids);
        large.bind(next,centers);
        next += Block::bytes(centers);
        for (uint32_t i=0; i<pageCount; ++i) {
            pages[i].bind(next,pageBytes);
            next += Block::bytes(pageBytes);
        }
        assert(next==arena.get()+length);
    }
    uint64_t fallbacks() const noexcept { return overflow.load(std::memory_order_relaxed); }

    // Register once at module startup, before any Jolt objects are made.
    static void install() {
        upstream = JPH::AlignedAllocate;
        release = JPH::AlignedFree;
        JPH::Allocate = [](size_t size) { return allocate(size,normal); };
        JPH::Reallocate = resize;
        JPH::Free = free;
        JPH::AlignedAllocate = allocate;
        JPH::AlignedFree = free;
    }
    void enterWorker() { current = {this,true}; }
    static void leaveWorker() { current = {}; }
    // CharacterVirtual retains an array of contacts. A listener also owns
    // a map of active contacts. Both are local to the query. Lease aligned
    // blocks from scratch, including room for growth during a move.
    class LocalArrays {
        struct Storage {
            JPH::TempAllocator& allocator;
            uint32_t bytes;
            std::byte* data;
            Storage(JPH::TempAllocator& a,uint32_t count,uint32_t capacity) :
                allocator(a), bytes(uint32_t(count*Block::bytes(capacity))),
                data(static_cast<std::byte*>(a.Allocate(bytes))) {}
            ~Storage() { allocator.Free(data,bytes); }
        } storage;
        Block blocks[6];
        Active previous;
    public:
        LocalArrays(StepBuffers& owner,JPH::TempAllocator& allocator,uint32_t capacity,bool listener) :
            storage(allocator,listener ? 6u : 2u,capacity), previous(current) {
            const uint32_t count=listener ? 6u : 2u;
            for (uint32_t i=0;i<count;++i)
                blocks[i].bind(storage.data+i*Block::bytes(capacity),capacity);
            current={&owner,true,blocks,count};
        }
        LocalArrays(const LocalArrays&) = delete;
        LocalArrays& operator=(const LocalArrays&) = delete;
        ~LocalArrays() { current=previous; }
    };
    enum class Phase { Open, Update };
    class Scope {
        Active previous;
    public:
        explicit Scope(StepBuffers& buffers, Phase phase = Phase::Update) noexcept :
            previous(std::exchange(current,Active{&buffers,phase==Phase::Update})) {}
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        ~Scope() { current = previous; }
    };
};

} // namespace cosmic::physics
