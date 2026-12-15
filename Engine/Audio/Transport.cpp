#include "Transport.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace cosmic::audio {
namespace {
static_assert(std::atomic_uint64_t::is_always_lock_free);

void scale(Stereo& value,float gain) noexcept {
    value.left*=gain;
    value.right*=gain;
}

} // namespace

Transport::Transport(TransportLimits limits):config(limits) {
    if (!std::has_single_bit(limits.capacity) || limits.capacity>(1u<<20) ||
        limits.start>limits.ceiling || !limits.ceiling || limits.ceiling>limits.capacity ||
        limits.fade>limits.capacity)
        throw std::invalid_argument("Invalid audio queue limits");
    samples.resize(limits.capacity);
}

uint32_t Transport::writable() const noexcept {
    const auto end=writer.end.load(std::memory_order_relaxed);
    const auto start=reader.start.load(std::memory_order_acquire);
    return config.capacity-uint32_t(end-start);
}

bool Transport::push(std::span<const Stereo> data) noexcept {
    if (data.empty()) return true;
    if (data.size()>writable()) {
        writer.rejected.fetch_add(data.size(),std::memory_order_relaxed);
        return false;
    }
    const auto end=writer.end.load(std::memory_order_relaxed);
    const auto offset=uint32_t(end)&(config.capacity-1);
    const auto first=std::min(data.size(),size_t(config.capacity-offset));
    std::memcpy(samples.data()+offset,data.data(),first*sizeof(Stereo));
    if (first<data.size())
        std::memcpy(samples.data(),data.data()+first,(data.size()-first)*sizeof(Stereo));
    writer.end.store(end+data.size(),std::memory_order_release);
    return true;
}

void Transport::clear() noexcept {
    writer.cut.store(writer.end.load(std::memory_order_relaxed),std::memory_order_release);
}

uint32_t Transport::pull(std::span<Stereo> output) noexcept {
    if (output.empty()) return 0;
    auto start=reader.start.load(std::memory_order_relaxed);
    // Acquire the published end first. A clear followed by a publication
    // must be visible if we observe even one frame of that publication.
    const auto end=writer.end.load(std::memory_order_acquire);
    const auto cut=writer.cut.load(std::memory_order_acquire);
    auto available=uint32_t(end-start);
    if (cut!=reader.seen) {
        const auto skip=cut-start;
        reader.seen=cut;
        reader.running=false;
        if (skip<=config.capacity) {
            reader.skipped.fetch_add(skip,std::memory_order_relaxed);
            start=cut;
            // A producer can publish and clear once more between the
            // two loads. Do not copy anything past the observed end.
            available=skip<available ? available-uint32_t(skip) : 0;
        }
    }

    const auto demand=uint32_t(std::min<size_t>(config.capacity,output.size()));
    const auto minimum=std::max(config.start,demand);
    if (available>std::max(config.ceiling,demand)) {
        const auto skip=available-minimum;
        reader.skipped.fetch_add(skip,std::memory_order_relaxed);
        start+=skip;
        available-=skip;
        reader.running=false;
    }
    if (!reader.running) {
        if (available<minimum) {
            reader.start.store(start,std::memory_order_release);
            std::ranges::fill(output,Stereo{});
            return 0;
        }
        reader.running=true;
        reader.ramp=config.fade;
    }

    const auto count=std::min(available,demand);
    const auto offset=uint32_t(start)&(config.capacity-1);
    const auto first=std::min(count,config.capacity-offset);
    std::memcpy(output.data(),samples.data()+offset,first*sizeof(Stereo));
    if (first<count)
        std::memcpy(output.data()+first,samples.data(),(count-first)*sizeof(Stereo));
    reader.start.store(start+count,std::memory_order_release);

    // Recheck the epoch after copying. If a level or playback session was
    // discarded during the copy, none of those samples reach the device.
    if (writer.cut.load(std::memory_order_acquire)!=cut) {
        reader.skipped.fetch_add(count,std::memory_order_relaxed);
        reader.running=false;
        std::ranges::fill(output,Stereo{});
        return 0;
    }
    for (uint32_t i=0;i<count && reader.ramp;++i) {
        --reader.ramp;
        scale(output[i],float(config.fade-reader.ramp)/float(config.fade));
    }
    if (count<output.size()) {
        const auto fade=std::min(config.fade,count);
        for (uint32_t i=0;i<fade;++i)
            scale(output[count-1-i],float(i)/float(fade));
        std::ranges::fill(output.subspan(count),Stereo{});
        reader.missing.fetch_add(output.size()-count,std::memory_order_relaxed);
        reader.underruns.fetch_add(1,std::memory_order_relaxed);
        reader.running=false;
    }
    reader.played.fetch_add(count,std::memory_order_relaxed);
    return count;
}

void Transport::discard() noexcept {
    const auto end=writer.end.load(std::memory_order_relaxed);
    const auto start=reader.start.load(std::memory_order_relaxed);
    reader.skipped.fetch_add(end-start,std::memory_order_relaxed);
    reader.running=false;
    reader.seen=end;
    writer.cut.store(end,std::memory_order_release);
    reader.start.store(end,std::memory_order_release);
}

Delivery Transport::delivery() const noexcept {
    const auto start=reader.start.load(std::memory_order_acquire);
    const auto end=writer.end.load(std::memory_order_acquire);
    return {end,writer.rejected.load(std::memory_order_relaxed),
            reader.played.load(std::memory_order_relaxed),reader.skipped.load(std::memory_order_relaxed),
            reader.missing.load(std::memory_order_relaxed),reader.underruns.load(std::memory_order_relaxed),
            uint32_t(std::min<uint64_t>(end-start,config.capacity))};
}

} // namespace cosmic::audio
