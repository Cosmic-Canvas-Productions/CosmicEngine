#include "TraceOutput.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <vector>

namespace cosmic::trace {
namespace {
struct Writer {
    std::string text;
    Writer& operator<<(std::string_view s) { text.append(s); return *this; }
    Writer& operator<<(uint64_t n) {
        char digits[24];
        auto result = std::to_chars(digits,digits + sizeof(digits),n);
        text.append(digits,result.ptr);
        return *this;
    }
    void label(const Event& event) {
        if (!event.label.front()) return;
        text += ",\"label\":\"";
        for (auto c : event.label) {
            if (!c) break;
            if (c == '"' || c == '\\') text += '\\';
            text += c;
        }
        text += '"';
    }
};

std::string_view units(Kind kind) {
    switch (unit(kind)) {
    case Unit::Span: return "span";
    case Unit::Nanoseconds: return "ns";
    case Unit::Bytes: return "bytes";
    }
    return "unknown";
}
} // namespace

std::string json(const Recorder& recorder, uint64_t after, size_t limit, bool totals) {
    return json(recorder,after,limit,totals,{});
}

std::string json(const Recorder& recorder,uint64_t after,size_t limit,bool totals,std::span<const Measurement> summary) {
    if (summary.size()>128) throw std::invalid_argument("Too many telemetry summary values");
    if (limit > Recorder::maxCapacity) throw std::invalid_argument("Invalid telemetry page size");
    const auto available = recorder.read(after,{});
    // Reserve an entire requested live page. A stopped capture cannot grow
    // without an explicit mode change.
    const size_t n = available.enabled ? available.capacity : available.retained;
    std::vector<Event> buffer(std::min(limit,n));
    const auto page = recorder.read(after,buffer);
    Writer out;
    out.text.reserve(2048 + page.count * 160);
    out << "{\"schema\":1,\"session\":\"" << page.session << "\",\"version\":\"" << page.version
        << "\",\"enabled\":" << (page.enabled ? "true" : "false") << ",\"next\":\"" << page.next
        << "\",\"latest\":\"" << page.latest << "\",\"missed\":\"" << page.missed
        << "\",\"retained\":" << page.retained << ",\"capacity\":" << page.capacity;
    if (!summary.empty()) {
        out << ",\"measurements\":{";
        for (size_t i=0;i<summary.size();i++) {
            const auto& item=summary[i];
            if (item.name.empty() || item.name.size()>64 ||
                item.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=std::string_view::npos ||
                std::ranges::any_of(summary.first(i),[&](const Measurement& prior) { return prior.name==item.name; }))
                throw std::invalid_argument("Invalid telemetry measurement name");
            if (i) out << ",";
            out << "\"" << item.name << "\":";
            if (item.value==UINT64_MAX) out << "null";
            else out << item.value;
        }
        out << "}";
    }
    if (totals) {
        out << ",\"counters\":[";
        for (size_t i = 0; i < size_t(Kind::Count); ++i) {
            const auto kind = Kind(i);
            const auto value = recorder.counter(kind);
            if (i) out << ",";
            out << "{\"kind\":\"" << name(kind) << "\",\"unit\":\"" << units(kind)
                << "\",\"count\":\"" << value.count << "\",\"last\":" << value.last
                << ",\"failures\":\"" << value.failures << "\"}";
        }
        out << "]";
    }
    out << ",\"events\":[";
    for (size_t i = 0; i < page.count; ++i) {
        const auto& e = buffer[i];
        if (i) out << ",";
        out << "{\"sequence\":\"" << e.sequence << "\",\"thread\":" << e.thread
            << ",\"kind\":\"" << name(e.kind) << "\",\"unit\":\"" << units(e.kind)
            << "\",\"atNs\":" << e.atNs << ",\"durationNs\":" << e.durationNs << ",\"value\":" << e.value
            << ",\"frame\":\"" << e.ids.frame << "\",\"tick\":\"" << e.ids.tick
            << "\",\"world\":\"" << e.ids.world << "\",\"submission\":\"" << e.ids.submission
            << "\",\"failed\":" << (e.failed ? "true" : "false");
        out.label(e);
        out << "}";
    }
    out << "]}";
    return std::move(out.text);
}

} // namespace cosmic::trace
