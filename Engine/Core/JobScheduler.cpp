#include "JobScheduler.hpp"
#include "Telemetry.hpp"

#include <algorithm>
#include <bit>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace cosmic {
namespace {
// Reject a cycle even when a callback enters a different pool first.
struct Execution {
    const void* pool;
    Execution* previous;
    static thread_local Execution* current;
    explicit Execution(const void* owner) : pool(owner), previous(current) { current = this; }
    ~Execution() { current = previous; }
    static void check(const void* pool) {
        for (auto* p = current; p; p = p->previous)
            if (p->pool == pool) throw std::logic_error("Recursive scheduler operation");
    }
};
thread_local Execution* Execution::current{};

constexpr std::array labels{"frame","normal","background"};
constexpr uint64_t bit(unsigned index) noexcept { return uint64_t{1} << index; }
}

struct JobScheduler::State {
    struct Group {
        JobPriority priority;
        void* payload;
        Call call;
        std::atomic_bool stopped{};
        JobContext context;
        std::exception_ptr failure;
        trace::Context traceContext = trace::current();
        std::array<trace::Recorder::Start,maxJobs> queued;
        std::array<uint64_t,maxJobs> successors{};
        std::array<uint8_t,maxJobs> remaining{};
        uint64_t ready{};
        unsigned running{}, started{}, finished{}, helpers{};

        Group(std::span<const uint64_t> parents, JobPriority lane, const std::stop_token& token,
              void* value, Call execute) : priority(lane), payload(value), call(execute), context(stopped,token) {
            for (unsigned i = 0; i < parents.size(); ++i) {
                auto mask = parents[i];
                if (mask >= bit(i)) throw std::invalid_argument("A job can depend only on earlier jobs");
                if (!mask) ready |= bit(i);
                remaining[i] = uint8_t(std::popcount(mask));
                while (mask) {
                    successors[std::countr_zero(mask)] |= bit(i);
                    mask &= mask-1;
                }
            }
        }

        void stamp(uint64_t jobs) noexcept {
            if (auto* recorder = traceContext.recorder; recorder && jobs) {
                const auto time = recorder->start();
                while (jobs) {
                    queued[std::countr_zero(jobs)] = time;
                    jobs &= jobs-1;
                }
            }
        }

        void complete(unsigned i) noexcept {
            ++finished;
            uint64_t released{};
            for (auto mask = successors[i]; mask; mask &= mask-1) {
                const auto child = unsigned(std::countr_zero(mask));
                if (!--remaining[child]) released |= bit(child);
            }
            stamp(released);
            ready |= released;
        }
    };

    std::mutex gate, closing;
    std::condition_variable work, changed;
    std::vector<std::jthread> workers;
    std::array<Group*,maxGroups> groups{};
    const unsigned capacity;
    unsigned limit{1}, activeHelpers{}, backgroundHelpers{};
    // Only the low capacity bits are used. A round-robin cursor per class
    // prevents a wide dependency graph from monopolising its own priority.
    uint64_t occupied{};
    std::array<uint64_t,3> runnable{};
    std::array<unsigned,3> cursor{};
    JobStats totals;
    bool stopped{};

    explicit State(unsigned slots) : capacity(slots) {}
    ~State() { shutdown(); }

    void shutdown() {
        std::lock_guard join(closing);
        std::unique_lock lock(gate);
        stopped = true;
        for (auto* group : groups)
            if (group) group->stopped.store(true,std::memory_order_relaxed);
        work.notify_all();
        changed.notify_all();
        changed.wait(lock,[&] { return !occupied; });
        lock.unlock();
        workers.clear();
    }

    unsigned select() noexcept {
        for (unsigned i = 0; i < runnable.size(); ++i) {
            auto available = runnable[i];
            if (!available) continue;
            // Keep at least one helper available for non-background work
            // when the pool has two or more helpers.
            if (i == unsigned(JobPriority::Background) && backgroundHelpers >= (limit > 3 ? limit-2u : 1u))
                continue;
            const auto upper = available & (~uint64_t{} << cursor[i]);
            const unsigned slot = unsigned(std::countr_zero(upper ? upper : available));
            cursor[i] = (slot+1)%maxGroups;
            return slot;
        }
        return maxGroups;
    }

    void execute(unsigned slot, bool helper, std::unique_lock<std::mutex>& lock) {
        auto& group = *groups[slot];
        const auto lane = unsigned(group.priority);
        const bool background = group.priority == JobPriority::Background;
        if (group.context.cancelled()) {
            group.ready = 0;
            runnable[lane] &= ~bit(slot);
            changed.notify_all();
            return;
        }
        const unsigned job = unsigned(std::countr_zero(group.ready));
        group.ready &= group.ready-1;
        if (!group.ready) runnable[lane] &= ~bit(slot);
        ++group.running;
        ++group.started;
        if (helper) {
            ++group.helpers;
            ++activeHelpers;
            if (background) ++backgroundHelpers;
            totals.peakHelpers = std::max(totals.peakHelpers,activeHelpers);
        }
        lock.unlock();
        std::exception_ptr failure;
        {
            Execution current(this);
            trace::Binding origin(group.traceContext);
            if (auto* recorder = group.traceContext.recorder)
                recorder->finish(group.queued[job],group.traceContext.ids,trace::Kind::DispatchDelay,
                                 job,false,labels[lane]);
            trace::Span task(trace::Kind::Worker,1,labels[lane]);
            try {
                group.call(group.payload,job,group.context);
            } catch (...) {
                failure = std::current_exception();
                group.stopped.store(true,std::memory_order_relaxed);
                task.failure();
            }
        }
        lock.lock();
        if (failure && !group.failure) group.failure = std::move(failure);
        // Keep the task in flight while a losing exception is disposed.
        if (failure) {
            lock.unlock();
            failure = {};
            lock.lock();
        }
        if (helper) {
            --activeHelpers;
            if (background) --backgroundHelpers;
        }
        --group.running;
        const auto previous = group.ready;
        if (!group.context.cancelled()) group.complete(job);
        else group.ready = 0;
        if (group.ready) runnable[lane] |= bit(slot);
        else runnable[lane] &= ~bit(slot);
        // No callback can still touch its own task after this point.
        if (!group.running || group.ready) changed.notify_all();
        const auto released = group.ready & ~previous;
        if (std::popcount(released) > 1) work.notify_all();
        else if (released || (helper && background && runnable[lane])) work.notify_one();
    }

    void assist() {
        std::unique_lock lock(gate);
        while (!stopped) {
            const auto slot = select();
            if (slot == maxGroups) work.wait(lock);
            else execute(slot,true,lock);
        }
    }
};

JobScheduler::JobScheduler(unsigned concurrency, unsigned capacity) {
    if (!concurrency || concurrency > maxJobs || !capacity || capacity > maxGroups)
        throw std::invalid_argument("Job concurrency and group capacity must be between 1 and 64");
    state = std::make_unique<State>(capacity);
    state->workers.reserve(concurrency-1);
    // Publish the final helper count before the first worker examines it.
    std::lock_guard lock(state->gate);
    for (unsigned i = 1; i < concurrency; ++i) {
        try {
            state->workers.emplace_back([s=state.get()] { s->assist(); });
            ++state->limit;
        } catch (const std::system_error&) {
            break; // The caller can still finish the entire group alone.
        }
    }
}

JobScheduler::~JobScheduler() = default;
unsigned JobScheduler::concurrency() const noexcept { return state->limit; }

void JobScheduler::shutdown() {
    Execution::check(state.get());
    state->shutdown();
}

JobStats JobScheduler::stats() const {
    std::lock_guard lock(state->gate);
    return state->totals;
}

JobResult JobScheduler::schedule(std::span<const uint64_t> parents, JobPriority priority,
                                 const std::stop_token& cancel, void* data, Call call) {
    auto& pool = *state;
    Execution::check(&pool);
    const auto lane = unsigned(priority);
    if (parents.size() > maxJobs || lane >= labels.size())
        throw std::invalid_argument("Invalid job group size or priority");
    State::Group group(parents,priority,cancel,data,call);
    trace::Span batch(trace::Kind::Batch,parents.size(),labels[lane]);
    std::unique_lock lock(pool.gate);
    if (pool.stopped) return JobResult::Closed;
    if (cancel.stop_requested()) return JobResult::Cancelled;
    if (parents.empty()) return JobResult::Complete;
    auto& stats = pool.totals;
    const unsigned margin = priority != JobPriority::Frame && pool.capacity > 1 ? 1u : 0u;
    if (stats.active >= pool.capacity-margin) {
        ++stats.rejected;
        return JobResult::Busy;
    }
    const auto slot = unsigned(std::countr_zero(~pool.occupied));
    pool.occupied |= bit(slot);
    pool.groups[slot] = &group;
    ++stats.accepted;
    ++stats.active;
    stats.peak = std::max(stats.peak,stats.active);
    group.stamp(group.ready);
    pool.runnable[lane] |= bit(slot);
    if (!std::has_single_bit(group.ready) && pool.limit > 1) pool.work.notify_all();
    for (;;) {
        if (group.ready && !group.context.cancelled()) {
            pool.execute(slot,false,lock);
        } else if (group.running) {
            trace::Span wait(trace::Kind::Join,0,labels[lane]);
            pool.changed.wait(lock,[&] { return !group.running || (group.ready && !group.context.cancelled()); });
        } else break;
    }
    pool.runnable[lane] &= ~bit(slot);
    pool.groups[slot] = nullptr;
    pool.occupied &= ~bit(slot);
    --stats.active;
    stats.assisted += group.helpers;
    const bool success = group.finished == parents.size();
    if (group.failure) ++stats.failed;
    else if (!success) ++stats.cancelled;
    else ++stats.completed;
    stats.tasks += group.started;
    if (!pool.occupied && pool.stopped) pool.changed.notify_all();
    lock.unlock();
    if (group.failure) std::rethrow_exception(group.failure);
    return success ? JobResult::Complete : JobResult::Cancelled;
}

} // namespace cosmic
