#pragma once

#include "Runtime.h"
#include <algorithm>
#include <limits>
#include <memory_resource>
#include <span>
#include <stdexcept>
#include <array>
#include <memory>

namespace cosmic::managed {

// Project access is serialized across an entire command, including the
// tick and the managed callback. No second lock or atomics on this path.
// A read copies records. No client ever sees a pointer into this ring.
class TickProfiler final {
public:
    explicit TickProfiler(std::pmr::memory_resource* resource) noexcept : history(nullptr,Release{resource}) {}
    TickProfiler(const TickProfiler&)=delete;
    TickProfiler& operator=(const TickProfiler&)=delete;

    void configure(uint64_t expected, uint32_t next, uint32_t clear) {
        if (expected!=version) throw std::invalid_argument("Stale profiler settings");
        if (next>COSMIC_PROFILE_SCRIPTS || clear>1)
            throw std::invalid_argument("Invalid profiler settings");
        if (next==mode && !clear) return;
        // Reserve storage before changing mode or dropping any samples.
        if (next && !history) {
            std::pmr::polymorphic_allocator<> storage(history.get_deleter().resource);
            history.reset(storage.new_object<Ring>());
        }
        if (clear) retained=0;
        if (clear && !next) history.reset();
        mode=next;
        ++version;
    }

    void reset() noexcept {
        history.reset();
        retained=mode=0;
        ++version;
    }

    CosmicTickSample* begin() noexcept {
        if (!mode || sequence==std::numeric_limits<uint64_t>::max()) return nullptr;
        auto& sample=(*history)[sequence%COSMIC_PROFILE_HISTORY];
        sample={};
        sample.sequence=++sequence;
        sample.mode=mode;
        if (retained<COSMIC_PROFILE_HISTORY) ++retained;
        return &sample;
    }

    CosmicProfilePage read(uint64_t after, std::span<CosmicTickSample> output) const {
        if (after>sequence) throw std::invalid_argument("Unknown profile cursor");
        const auto first=std::max(after,sequence-retained);
        const auto count=uint32_t(std::min<uint64_t>(sequence-first,output.size()));
        if (count) {
            const size_t start=size_t(first%COSMIC_PROFILE_HISTORY);
            const auto one=std::min<size_t>(count,history->size()-start);
            std::copy_n(history->data()+start,one,output.data());
            if (one<count) std::copy_n(history->data(),count-one,output.data()+one);
        }
        return {first+count,sequence,first-after,version,count,mode};
    }

private:
    // A disabled profiler needs no storage, even with iterator debugging.
    // Allocate the fixed ring as one object. Creating a temporary PMR
    // container during reset could allocate inside a noexcept operation.
    using Ring=std::array<CosmicTickSample,COSMIC_PROFILE_HISTORY>;
    struct Release {
        std::pmr::memory_resource* resource;
        void operator()(Ring* ring) const noexcept {
            std::pmr::polymorphic_allocator<>(resource).delete_object(ring);
        }
    };
    std::unique_ptr<Ring,Release> history;
    uint64_t sequence{},version{};
    uint32_t mode{},retained{};
};

} // namespace cosmic::managed
