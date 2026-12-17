#include "Telemetry.hpp"
#include "FailureJournal.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <limits>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace cosmic::trace {
namespace {
constexpr auto relaxed = std::memory_order_relaxed;
constexpr std::array names{
    "frame", "render", "fixed", "gameplay", "batch", "dispatchDelay", "worker", "join",
    "playerRun", "rendererSetup", "renderStage", "pipeline", "pipelineJob", "graphicsInstall",
    "assetOpen", "assetRead", "levelPrepare", "levelActivate",
    "gpuFrame", "gpuPass", "allocatorActive", "allocatorReserved", "driverLocal", "driverBudget",
    "workingSet", "privateCommit", "managedAllocation", "assetBytes", "uploadBytes", "retainedAssets",
    "assetPeak", "assetReuse", "resourceBytes"
};
static_assert(names.size() == size_t(Kind::Count));
uint64_t nextSession() noexcept {
    // Give independent process launches distinct origins without recording
    // any workstation, user or path information in a capture.
    static std::atomic_uint64_t sessions{uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count())};
    return sessions.fetch_add(1,relaxed);
}
std::atomic_uint32_t threads{1};
thread_local Context active;

uint64_t clockNs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

uint32_t threadId() noexcept {
    thread_local const uint32_t thread = threads.fetch_add(1,relaxed);
    return thread;
}
} // namespace

std::string_view name(Kind kind) noexcept {
    return kind < Kind::Count ? names[size_t(kind)] : "unknown";
}

Unit unit(Kind kind) noexcept {
    if (kind < Kind::GpuFrame) return Unit::Span;
    return kind < Kind::Allocation ? Unit::Nanoseconds : Unit::Bytes;
}

Recorder::Recorder(size_t capacity)
    : id(nextSession()), originNs(clockNs()), limit(capacity) {
    if (!capacity || capacity > maxCapacity) throw std::invalid_argument("Invalid telemetry capacity");
    failure::connect();
    if (failure::enabled()) {
        Binding scope(*this);
        sampleProcess(ticket({}));
    }
}

uint64_t Recorder::nowNs() const noexcept { return clockNs() - originNs; }

Recorder::Start Recorder::start() const noexcept {
    const auto mode = control.load(relaxed);
    return {mode, (mode & 1) || failure::enabled() ? nowNs() : 0};
}

void Recorder::configure(uint64_t expected, bool enabled, bool clear) {
    std::lock_guard lock(guard);
    const auto version = control.load(relaxed) >> 1;
    if (version != expected) throw std::invalid_argument("Stale telemetry settings");
    if (version == std::numeric_limits<uint64_t>::max() >> 1)
        throw std::overflow_error("Telemetry version exhausted");
    if (enabled && !events) events = std::make_unique<Event[]>(limit);
    if (clear) {
        retained = 0;
        if (!enabled) events.reset();
    }
    control.store(((version + 1) << 1) | uint64_t(enabled),std::memory_order_release);
}

Page Recorder::read(uint64_t after, std::span<Event> output) const {
    std::lock_guard lock(guard);
    if (after > last) throw std::invalid_argument("Unknown telemetry cursor");
    const auto first = std::max(after,last - retained);
    const auto count = std::min(output.size(),size_t(last - first));
    if (count) {
        const auto start = size_t(first % limit);
        const auto prefix = std::min(count,limit - start);
        std::copy_n(events.get() + start,prefix,output.begin());
        std::copy_n(events.get(),count - prefix,output.begin() + prefix);
    }
    const auto mode = control.load(relaxed);
    return {id,mode >> 1,first + count,last,first - after,count,retained,limit,bool(mode & 1)};
}

void Recorder::observeMemory(Ticket key, DeviceSample sample) noexcept {
    if (key.session!=id || !key.ids.submission) return;
    std::lock_guard lock(guard);
    if (key.control!=control.load(relaxed)) return;
    sample.submission=key.ids.submission;
    sample.world=key.ids.world;
    sample.atNs=nowNs();
    latestDevice=sample;
}

MemoryReading Recorder::memory() const noexcept {
    std::lock_guard lock(guard);
    return {latestDevice,events ? limit*sizeof(Event) : 0};
}

Counter Recorder::counter(Kind kind) const noexcept {
    if (kind >= Kind::Count) return {};
    const auto& c = counters[size_t(kind)];
    return {c.count.load(relaxed),c.last.load(relaxed),c.failures.load(relaxed)};
}

void Recorder::append(Start span, Ids ids, Kind kind, uint64_t value, bool failed,
                      std::string_view label, bool duration) noexcept {
    if (kind >= Kind::Count) return;
    auto& c = counters[size_t(kind)];
    c.last.store(value,relaxed);
    c.count.fetch_add(1,relaxed);
    if (failed) c.failures.fetch_add(1,relaxed);
    const bool journal=failure::enabled();
    if (!(span.control & 1) && !journal) return;
    const auto end = nowNs();
    const auto elapsed=duration && end>=span.atNs ? end-span.atNs : 0;
    if (journal) {
        using failure::Phase;
        auto phase=failed ? Phase::Failed : duration ? Phase::Completed : Phase::Sample;
        if (phase==Phase::Completed && kind==Kind::Frame && !label.empty())
            phase=label=="retry" ? Phase::Retry : Phase::Subframe;
        failure::record(phase,kind,ids,value,elapsed);
    }
    if (!(span.control & 1)) return;
    const auto thread = threadId();
    std::lock_guard lock(guard);
    // A worker can retire after stop, clear or a new capture. Its sample
    // must not cross that boundary or touch a released ring.
    if (span.control != control.load(relaxed) || last == std::numeric_limits<uint64_t>::max()) return;
    auto& event = events[size_t(last % limit)];
    event = {++last, duration ? span.atNs : end, elapsed,
             value,ids,thread,kind,failed,{}};
    const auto length = std::min(label.size(),event.label.size() - 1);
    for (size_t i = 0; i < length; ++i) {
        const auto ch = static_cast<unsigned char>(label[i]);
        event.label[i] = ch >= 32 && ch < 127 ? char(ch) : '?';
    }
    retained = std::min(limit,retained + 1);
}

void Recorder::finish(Start stamp, Ids ids, Kind kind, uint64_t value, bool failed, std::string_view label) noexcept {
    append(stamp,ids,kind,value,failed,label,true);
}

void Recorder::sample(Ids ids, Kind kind, uint64_t value, std::string_view label) noexcept {
    append({control.load(relaxed),0},ids,kind,value,false,label,false);
}

void Recorder::resolve(Ticket key, Kind kind, uint64_t value, std::string_view label) noexcept {
    if (accepts(key)) append({key.control,0},key.ids,kind,value,false,label,false);
    else if (!key && key.session==id && failure::enabled())
        failure::record(failure::Phase::Sample,kind,key.ids,value);
}

Ticket ticket() noexcept { return active.recorder ? active.recorder->ticket(active.ids) : Ticket{}; }

void sampleProcess(Ticket key) noexcept {
#ifdef _WIN32
    if (!active.recorder || (!active.recorder->accepts(key) && !failure::enabled())) return;
    PROCESS_MEMORY_COUNTERS_EX state{};
    state.cb = sizeof(state);
    if (GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&state),state.cb)) {
        active.recorder->resolve(key,Kind::WorkingSet,state.WorkingSetSize);
        active.recorder->resolve(key,Kind::PrivateCommit,state.PrivateUsage);
    }
#else
    (void)key; // Unsupported counters stay absent.
#endif
}

Context current() noexcept { return active; }
Binding::Binding(Context context) noexcept : previous(active) { active = context; }
Binding::~Binding() { active = previous; }

Span::Span(Kind type, uint64_t value, std::string_view description, bool observe) noexcept
    : context(observe ? active : Context{}),
      started(context.recorder ? context.recorder->start() : Recorder::Start{}),
      detail(value), label(description), exceptions(context.recorder ? std::uncaught_exceptions() : 0), kind(type) {
    if (context.recorder && failure::enabled())
        failure::record(failure::Phase::Started,kind,context.ids,detail);
}

Span::~Span() {
    if (context.recorder)
        context.recorder->finish(started,context.ids,kind,detail,
                                 failed || std::uncaught_exceptions() > exceptions,label);
}

void sample(Kind kind, uint64_t value, std::string_view label) noexcept {
    if (active.recorder) active.recorder->sample(active.ids,kind,value,label);
}

} // namespace cosmic::trace
