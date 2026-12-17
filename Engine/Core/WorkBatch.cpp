#include "WorkBatch.hpp"
#include "JobScheduler.hpp"
#include "Telemetry.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace cosmic {

struct WorkBatch::State {
    JobScheduler* shared{};
    JobPriority priority{};
    std::mutex mutex;
    std::condition_variable ready, finished;
    std::vector<std::jthread> workers;
    bool stopping{};
    uint64_t generation{};
    size_t pending{};
    std::atomic_flag active;
    std::atomic_size_t next{};
    std::atomic_bool cancelled{};
    size_t count{};
    std::function<void(size_t)> task;
    std::exception_ptr failure;
    trace::Context context{};
    trace::Recorder::Start queued{};

    ~State() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_all();
        workers.clear(); // join before destroying synchronization objects
    }

    size_t execute() {
        size_t completed = 0;
        while (!cancelled.load(std::memory_order_relaxed)) {
            const size_t index = next.fetch_add(1,std::memory_order_relaxed);
            if (index >= count) break;
            try {
                task(index);
                ++completed;
            } catch (...) {
                cancelled.store(true,std::memory_order_relaxed);
                std::lock_guard lock(mutex);
                if (!failure) failure = std::current_exception();
                break;
            }
        }
        return completed;
    }

    void dispatch(bool helper) {
        if (!context.recorder) {
            execute();
            return;
        }
        trace::Binding bind(context);
        if (helper)
            context.recorder->finish(queued,context.ids,trace::Kind::DispatchDelay);
        // One span per participating lane, including any empty dispatch.
        // Work distribution and the individual task loop remain independent
        // of capture mode. No per-item clock or synchronization is needed.
        trace::Span lane(trace::Kind::Worker);
        lane.value(execute());
    }

    void worker() {
        std::unique_lock lock(mutex);
        uint64_t observed = 0;
        for (;;) {
            ready.wait(lock,[&] { return generation != observed || stopping; });
            if (stopping) return;
            observed = generation;
            lock.unlock();
            dispatch(true);
            lock.lock();
            if (!--pending) finished.notify_one();
        }
    }
};

WorkBatch::WorkBatch(unsigned concurrency) : state(std::make_unique<State>()) {
    if (!concurrency) throw std::invalid_argument("A work batch needs at least the caller");
    state->workers.reserve(concurrency-1);
    for (unsigned i = 1; i < concurrency; ++i) {
        try {
            state->workers.emplace_back([s=state.get()] { s->worker(); });
        } catch (const std::system_error&) {
            // Use the workers already created. The caller always remains.
            break;
        }
    }
}

WorkBatch::WorkBatch(JobScheduler& scheduler, JobPriority priority) : state(std::make_unique<State>()) {
    if (priority>JobPriority::Background) throw std::invalid_argument("Invalid batch priority");
    state->shared=&scheduler;
    state->priority=priority;
}

WorkBatch::~WorkBatch() = default;

unsigned WorkBatch::concurrency() const noexcept {
    return state->shared ? state->shared->concurrency() : unsigned(state->workers.size()+1);
}

void WorkBatch::run(size_t count, std::function<void(size_t)> job) {
    auto& s = *state;
    if (s.shared) {
        if (!count) return;
        if (!job) throw std::invalid_argument("Missing batch job");
        const auto result=s.shared->parallelFor(count,[&](size_t i,const JobContext&) { job(i); },s.priority);
        if (result==JobResult::Busy) throw std::runtime_error("Worker queue is full");
        if (result!=JobResult::Complete) throw std::runtime_error("Worker team stopped");
        return;
    }
    if (s.active.test_and_set()) throw std::logic_error("Overlapping work batches");
    struct Release {
        std::atomic_flag& flag;
        ~Release() { flag.clear(); }
    } release{s.active};
    if (!count) return;
    if (!job) throw std::invalid_argument("Missing batch job");
    trace::Span batch(trace::Kind::Batch,count);
    if (count == 1 || s.workers.empty()) {
        trace::Span lane(trace::Kind::Worker,count);
        for (size_t i = 0; i < count; ++i) job(i);
        return;
    }
    {
        std::lock_guard lock(s.mutex);
        s.task = std::move(job);
        s.count = count;
        s.next = 0;
        s.cancelled = false;
        s.failure = {};
        s.pending = s.workers.size();
        s.context = trace::current();
        if (s.context.recorder) s.queued = s.context.recorder->start();
        ++s.generation;
    }
    s.ready.notify_all();
    s.dispatch(false);
    {
        trace::Span wait(trace::Kind::Join);
        std::unique_lock lock(s.mutex);
        s.finished.wait(lock,[&] { return s.pending == 0; });
        s.context = {};
    }
    s.task = {};
    if (s.failure) std::rethrow_exception(std::exchange(s.failure,{}));
}

} // namespace cosmic
