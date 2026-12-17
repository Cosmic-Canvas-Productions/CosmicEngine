#include "Diagnostics.hpp"
#include "FailureJournal.hpp"

#include <algorithm>
#include <cassert>
#include <stdexcept>

namespace cosmic {
namespace {
std::pmr::memory_resource* requireResource(std::pmr::memory_resource* resource) {
    if (!resource) throw std::invalid_argument("Null memory resource");
    return resource;
}

// Preserve complete code points when shortening a UTF-8 diagnostic.
size_t copyText(auto& buffer, std::string_view input) {
    auto length = std::min(buffer.size(),input.size());
    if (length < input.size()) {
        while (length && (static_cast<unsigned char>(input[length]) & 0xC0) == 0x80) --length;
    }
    if (length) std::copy_n(input.data(),length,buffer.data());
    return length;
}
} // namespace

TrackingResource::TrackingResource(size_t byteLimit, std::pmr::memory_resource* upstream)
    : limit(byteLimit), source(requireResource(upstream)) {}

AllocationStats TrackingResource::stats() const {
    std::lock_guard lock(mutex);
    return current;
}

void* TrackingResource::do_allocate(size_t bytes, size_t alignment) {
    std::lock_guard lock(mutex);
    try {
        if (bytes > limit - current.bytes) throw std::bad_alloc();
        void* result = source->allocate(bytes,alignment);
        current.bytes += bytes;
        ++current.allocations;
        ++current.totalAllocations;
        current.peakBytes = std::max(current.peakBytes,current.bytes);
        current.peakAllocations = std::max(current.peakAllocations,current.allocations);
        return result;
    } catch (...) {
        ++current.failures;
        throw;
    }
}

void TrackingResource::do_deallocate(void* p, size_t bytes, size_t alignment) {
    std::lock_guard lock(mutex);
    assert(current.allocations && current.bytes >= bytes);
    source->deallocate(p,bytes,alignment);
    current.bytes -= bytes;
    --current.allocations;
}

DiagnosticLog::DiagnosticLog(size_t capacity, std::pmr::memory_resource* storage)
    : ring(capacity,requireResource(storage)) {
    if (!capacity) throw std::invalid_argument("Empty diagnostic log");
}

void DiagnosticLog::write(Severity severity, std::string_view category, std::string_view message,
                          LogSource source, bool shortened) {
    if (failure::enabled() && severity!=Severity::Info) {
        auto ids=trace::current().ids;
        if (source.generation) { ids.world=source.generation; ids.tick=source.tick; }
        failure::record(severity==Severity::Error ? failure::Phase::Error : failure::Phase::Warning,
                        trace::Kind::Count,ids,uint64_t(source.phase));
    }
    static_assert(LogRecord::categoryCapacity <= UINT8_MAX && LogRecord::messageCapacity <= UINT16_MAX);
    std::lock_guard lock(mutex);
    if (written == UINT64_MAX) throw std::overflow_error("Diagnostic sequence exhausted");
    auto& record = ring[written % ring.size()];
    record.sequence = ++written;
    record.timestamp = std::chrono::steady_clock::now();
    record.source = source;
    record.severity = severity;
    record.tagLength = uint8_t(copyText(record.tag,category));
    record.textLength = uint16_t(copyText(record.text,message));
    record.truncated = shortened || record.tagLength != category.size() || record.textLength != message.size();
}

LogPage DiagnosticLog::readInto(uint64_t after, std::span<LogRecord> destination) const {
    std::lock_guard lock(mutex);
    LogPage page{after,written};
    if (after >= written) return page;
    const auto available = std::min<uint64_t>(written-after,ring.size());
    page.missed = written-after-available;
    page.count = std::min(size_t(available),destination.size());
    if (!page.count) return page;
    const auto first = written-available;
    const auto offset = size_t(first % ring.size());
    const auto tail = std::min(page.count,ring.size()-offset);
    std::copy_n(ring.data()+offset,tail,destination.data());
    std::copy_n(ring.data(),page.count-tail,destination.data()+tail);
    page.next = first+page.count;
    return page;
}

LogSnapshot DiagnosticLog::read(uint64_t after) const {
    LogSnapshot result;
    auto page = readInto(after,{});
    if (after >= page.latest) return result;
    // Allocate outside the producer lock. A burst between the size query
    // and copy can require one more pass, bounded by the fixed ring size.
    result.records.resize(size_t(page.latest-after-page.missed));
    page = readInto(after,result.records);
    if (page.next < page.latest) {
        result.records.resize(ring.size());
        page = readInto(after,result.records);
    }
    result.records.resize(page.count);
    result.missed = page.missed;
    return result;
}

} // namespace cosmic
