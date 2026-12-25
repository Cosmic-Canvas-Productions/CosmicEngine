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

JobGraph::JobGraph(std::span<const Node> nodes) {
    if (nodes.size()>UINT32_MAX || nodes.size()==SIZE_MAX)
        throw std::length_error("Job graph exceeds its 32-bit node index range");
    incoming.resize(nodes.size());
    offsets.resize(nodes.size()+1);
    std::vector<uint32_t> seen(nodes.size(),UINT32_MAX);
    size_t edges=0;
    for (size_t i=0;i<nodes.size();++i) {
        const auto parents=nodes[i].parents;
        if (parents.size()>i) throw std::invalid_argument("Too many parents for a job");
        if (parents.size()>children.max_size()-edges) throw std::length_error("Too many job dependencies");
        edges+=parents.size();
        incoming[i]=uint32_t(parents.size());
        for (auto parent:parents) {
            if (parent>=i || seen[parent]==i)
                throw std::invalid_argument("Job dependencies must name distinct earlier jobs");
            seen[parent]=uint32_t(i);
            ++offsets[parent];
        }
    }
    // Count ends, then fill backwards to obtain starts and ascending
    // successor lists with no per-node allocation.
    children.resize(edges);
    for (size_t i=1;i<offsets.size();++i) offsets[i]+=offsets[i-1];
    for (size_t i=nodes.size();i>0;--i)
        for (auto parent:nodes[i-1].parents) children[--offsets[parent]]=uint32_t(i-1);
}

struct JobScheduler::State {
    // All storage is reserved before admission. Each node enters the
    // ready queue exactly once after its final predecessor completes.
    struct GraphRun {
        const JobGraph& graph;
        std::vector<uint32_t> remaining,ready;
        std::vector<trace::Recorder::Start> queued;
        size_t first{},end{};

        GraphRun(const JobGraph& source,bool tracing)
            : graph(source),remaining(source.incoming),ready(source.size()),queued(tracing ? source.size() : 0) {
            for (size_t i=0;i<remaining.size();++i)
                if (!remaining[i]) ready[end++]=uint32_t(i);
        }

        void stamp(size_t start,trace::Recorder* recorder) noexcept {
            if (!recorder || start==end) return;
            const auto time=recorder->start();
            while (start<end) queued[ready[start++]]=time;
        }

        unsigned complete(unsigned i,trace::Recorder* recorder) noexcept {
            const size_t start=end;
            for (size_t j=graph.offsets[i];j<graph.offsets[i+1];++j) {
                const auto child=graph.children[j];
                if (!--remaining[child]) ready[end++]=child;
            }
            stamp(start,recorder);
            return unsigned(end-start);
        }
    };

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
        std::unique_ptr<GraphRun> graph;
        uint64_t ready{};
        unsigned running{}, started{}, finished{}, helpers{};

        Group(std::span<const uint64_t> parents, const JobGraph* nodes, JobPriority lane, const std::stop_token& token,
              void* value, Call execute) : priority(lane), payload(value), call(execute), context(stopped,token) {
            if (nodes) graph=std::make_unique<GraphRun>(*nodes,traceContext.recorder!=nullptr);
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

        bool hasReady() const noexcept { return graph ? graph->first<graph->end : ready!=0; }
        bool start() noexcept {
            if (graph) {
                graph->stamp(0,traceContext.recorder);
                return graph->end>1;
            }
            stamp(ready);
            return !std::has_single_bit(ready);
        }
        unsigned take() noexcept {
            if (graph) return graph->ready[graph->first++];
            const auto job=unsigned(std::countr_zero(ready));
            ready &= ready-1;
            return job;
        }
        void discard() noexcept {
            if (graph) graph->first=graph->end;
            else ready=0;
        }
        unsigned complete(unsigned i) noexcept {
            ++finished;
            if (graph) return graph->complete(i,traceContext.recorder);
            uint64_t released{};
            for (auto mask = successors[i]; mask; mask &= mask-1) {
                const auto child = unsigned(std::countr_zero(mask));
                if (!--remaining[child]) released |= bit(child);
            }
            stamp(released);
            ready |= released;
            return unsigned(std::popcount(released));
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
            group.discard();
            runnable[lane] &= ~bit(slot);
            changed.notify_all();
            return;
        }
        const unsigned job=group.take();
        if (!group.hasReady()) runnable[lane] &= ~bit(slot);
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
                recorder->finish(group.graph ? group.graph->queued[job] : group.queued[job],
                                 group.traceContext.ids,trace::Kind::DispatchDelay,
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
        unsigned released{};
        if (!group.context.cancelled()) released=group.complete(job);
        else group.discard();
        if (group.hasReady()) runnable[lane] |= bit(slot);
        else runnable[lane] &= ~bit(slot);
        // No callback can still touch its own task after this point.
        if (!group.running || group.hasReady()) changed.notify_all();
        if (released>1) work.notify_all();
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

JobResult JobScheduler::schedule(std::span<const uint64_t> parents, const JobGraph* graph, JobPriority priority,
                                 const std::stop_token& cancel, void* data, Call call) {
    auto& pool = *state;
    Execution::check(&pool);
    const auto lane = unsigned(priority);
    if (parents.size() > maxJobs || lane >= labels.size())
        throw std::invalid_argument("Invalid job group size or priority");
    State::Group group(parents,graph,priority,cancel,data,call);
    const size_t count=graph ? graph->size() : parents.size();
    trace::Span batch(trace::Kind::Batch,count,labels[lane]);
    std::unique_lock lock(pool.gate);
    if (pool.stopped) return JobResult::Closed;
    if (cancel.stop_requested()) return JobResult::Cancelled;
    if (!count) return JobResult::Complete;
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
    const bool multiple=group.start();
    pool.runnable[lane] |= bit(slot);
    if (multiple && pool.limit > 1) pool.work.notify_all();
    for (;;) {
        if (group.hasReady() && !group.context.cancelled()) {
            pool.execute(slot,false,lock);
        } else if (group.running) {
            trace::Span wait(trace::Kind::Join,0,labels[lane]);
            pool.changed.wait(lock,[&] { return !group.running || (group.hasReady() && !group.context.cancelled()); });
        } else break;
    }
    pool.runnable[lane] &= ~bit(slot);
    pool.groups[slot] = nullptr;
    pool.occupied &= ~bit(slot);
    --stats.active;
    stats.assisted += group.helpers;
    const bool success = group.finished == count;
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
