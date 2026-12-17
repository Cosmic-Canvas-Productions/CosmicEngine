#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

namespace cosmic::trace {

// Durations on CPU threads use steady-clock offsets within a recorder.
// A device duration is a measurement at resolution time, never a CPU span.
enum class Kind : uint8_t {
    Frame, Render, Fixed, Gameplay, Batch, DispatchDelay, Worker, Join,
    PlayerRun, RendererSetup, RenderStage, Pipeline, PipelineJob, GraphicsInstall, AssetOpen, AssetRead, LevelPrepare, LevelActivate,
    GpuFrame, GpuPass, Allocation, Reserved, DriverLocal, DriverBudget, WorkingSet,
    PrivateCommit, ManagedAllocation, AssetBytes, UploadBytes, RetainedAssets, AssetPeak, AssetReuse,
    ResourceBytes, Count
};
enum class Unit : uint8_t { Span, Nanoseconds, Bytes };
std::string_view name(Kind kind) noexcept;
Unit unit(Kind kind) noexcept;

struct Ids {
    uint64_t frame{}, tick{}, world{}, submission{}; // zero denotes no association
    bool operator==(const Ids&) const = default;
};

struct Event {
    uint64_t sequence{}, atNs{}, durationNs{}, value{};
    Ids ids;
    uint32_t thread{};
    Kind kind{};
    bool failed{};
    std::array<char,64> label{}; // optional bounded ASCII pass or stage name
};

struct Page {
    uint64_t session{}, version{}, next{}, latest{}, missed{};
    size_t count{}, retained{}, capacity{};
    bool enabled{};
};

struct Counter {
    uint64_t count{}, last{}, failures{};
};

// Coherent off-thread readback. A sample is tied to a recorder, world and
// successful submission. It carries no Vulkan object or host pointer.
struct DeviceSample {
    uint64_t allocated{}, reserved{}, limit{}, driverLocal{}, driverBudget{}, frameLeases{};
    uint64_t submission{}, world{}, atNs{};
    bool reportsBudget{};
};
struct MemoryReading {
    DeviceSample device;
    uint64_t traceBytes{};
};

// Stable metadata for asynchronous results. No borrowed recorder pointer.
struct Ticket {
    uint64_t session{}, control{};
    Ids ids;
    explicit operator bool() const noexcept { return (control & 1) != 0; }
};

class Span;
class Recorder final {
public:
    static constexpr size_t maxCapacity = 131072;
    explicit Recorder(size_t capacity = 8192);
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // Initial version is zero. Every successful control operation changes it.
    // Allocate before publishing a new mode. Stop preserves the existing ring.
    // Stop + clear releases it. Counters survive a clear.
    void configure(uint64_t expectedVersion, bool enabled, bool clear = false);
    Page read(uint64_t after, std::span<Event> output) const;
    Counter counter(Kind kind) const noexcept;
    void observeMemory(Ticket key, DeviceSample sample) noexcept;
    MemoryReading memory() const noexcept;
    bool enabled() const noexcept { return (control.load(std::memory_order_relaxed) & 1) != 0; }
    uint64_t session() const noexcept { return id; }
    uint64_t nowNs() const noexcept;

    // Captured at enqueue for operations that finish on another thread.
    struct Start { uint64_t control{}, atNs{}; };
    Start start() const noexcept;
    void finish(Start start, Ids ids, Kind kind, uint64_t value = 0, bool failed = false,
                std::string_view label = {}) noexcept;
    void sample(Ids ids, Kind kind, uint64_t value, std::string_view label = {}) noexcept;
    Ticket ticket(Ids ids) const noexcept { return {id,control.load(std::memory_order_relaxed),ids}; }
    bool accepts(Ticket key) const noexcept {
        return key && key.session == id && key.control == control.load(std::memory_order_relaxed);
    }
    void resolve(Ticket key, Kind kind, uint64_t value, std::string_view label = {}) noexcept;
private:
    struct Totals { std::atomic_uint64_t count{}, last{}, failures{}; };
    void append(Start start, Ids ids, Kind kind, uint64_t value, bool failed,
                std::string_view label, bool duration) noexcept;
    const uint64_t id, originNs;
    const size_t limit;
    std::atomic_uint64_t control{};
    std::array<Totals, size_t(Kind::Count)> counters{};
    mutable std::mutex guard;
    DeviceSample latestDevice{};
    std::unique_ptr<Event[]> events;
    uint64_t last{};
    size_t retained{};
};

// A context is borrowed, never global project state. Propagate it only to
// joined work or hold the owning recorder alive until the operation completes.
struct Context {
    Recorder* recorder{};
    Ids ids;
};
Context current() noexcept;
Ticket ticket() noexcept;
void sampleProcess(Ticket key) noexcept;

class Binding final {
public:
    explicit Binding(Context context) noexcept;
    explicit Binding(Recorder& recorder, Ids ids = {}) noexcept : Binding(Context{&recorder, ids}) {}
    ~Binding();
    Binding(const Binding&) = delete;
    Binding& operator=(const Binding&) = delete;
private:
    Context previous;
};

// Scopes have no ownership and allocate nothing. Keep labels alive for their
// duration. The recorder copies a bounded label when the event is published.
class Span final {
public:
    explicit Span(Kind kind, uint64_t value = 0, std::string_view label = {}, bool observe = true) noexcept;
    ~Span();
    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;
    void failure() noexcept { failed = true; }
    void value(uint64_t n) noexcept { detail = n; }
    void finishFrame(uint64_t tick, std::string_view outcome = {}) noexcept {
        context.ids.tick = tick;
        label = outcome;
    }
private:
    Context context;
    Recorder::Start started;
    uint64_t detail;
    std::string_view label;
    int exceptions;
    Kind kind;
    bool failed{};
};

void sample(Kind kind, uint64_t value, std::string_view label = {}) noexcept;

// For human and agent inspection off the timing path. A single locked copy
// gives one coherent page. Lifetime counters are individually sampled.
std::string json(const Recorder& recorder, uint64_t after, size_t limit, bool totals = true);

} // namespace cosmic::trace
