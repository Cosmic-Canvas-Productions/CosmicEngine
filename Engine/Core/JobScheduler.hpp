#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <stdexcept>
#include <vector>

namespace cosmic {

enum class JobPriority : uint8_t { Frame, Normal, Background };
enum class JobResult : uint8_t { Complete, Cancelled, Busy, Closed };

// Compile a graph once and share it across independent submissions. Every
// dependency names a distinct earlier node. The constructor copies the
// graph, so neither the nodes nor the parent lists need to stay alive.
class JobGraph final {
public:
    struct Node { std::span<const uint32_t> parents{}; };
    explicit JobGraph(std::span<const Node> nodes);
    size_t size() const noexcept { return incoming.size(); }
private:
    friend class JobScheduler;
    std::vector<uint32_t> incoming,children;
    std::vector<size_t> offsets;
};

struct JobStats {
    uint64_t accepted{}, rejected{}, completed{}, cancelled{}, failed{};
    uint64_t tasks{}, assisted{};
    unsigned active{}, peak{}, peakHelpers{};
};

// Available for one callback, including on the submitting thread. Check at
// bounded intervals in lengthy work. A sibling failure also cancels the group.
class JobContext final {
public:
    bool cancelled() const noexcept {
        return stopped.load(std::memory_order_relaxed) || token.stop_requested();
    }
private:
    friend class JobScheduler;
    JobContext(const std::atomic_bool& stop, const std::stop_token& external)
        : stopped(stop), token(external) {}
    const std::atomic_bool& stopped;
    const std::stop_token& token;
};

// A fixed team shared by concurrent clients. The submitting thread always
// participates in its own group. All borrowed data, including trace context,
// is released before return. Long-running asynchronous preparation can submit
// from its existing loader thread. No deferred callback owns a scene pointer.
class JobScheduler final {
public:
    // maxJobs is the inline dependency mask width. runGraph accepts
    // larger graphs in one admission slot with the same priority rules.
    static constexpr unsigned maxJobs = 64, maxGroups = 64;
    // Concurrency includes one caller and the shared helpers. Additional
    // submitters supply their own calling threads. Reserve one group slot
    // for Frame work when capacity > 1.
    explicit JobScheduler(unsigned concurrency, unsigned capacity = 16);
    ~JobScheduler();
    JobScheduler(const JobScheduler&) = delete;
    JobScheduler& operator=(const JobScheduler&) = delete;
    unsigned concurrency() const noexcept;
    JobStats stats() const;

    // Each bit in parents[i] names an earlier job. The callback receives
    // (size_t index, const JobContext&). Called concurrently on independent
    // tasks. A failed task prevents successors, drains siblings and rethrows.
    // Busy and Closed never execute the callback. Nested submission to the
    // same scheduler is rejected. The callback and masks need only survive run.
    template<class F>
    [[nodiscard]] JobResult run(std::span<const uint64_t> parents, F&& callback,
                                JobPriority priority = JobPriority::Normal, std::stop_token cancel = {}) {
        auto call = [&](size_t i, const JobContext& context) { callback(i,context); };
        return schedule(parents,nullptr,priority,cancel,&call,[](void* data,size_t i,const JobContext& context) {
            (*static_cast<decltype(call)*>(data))(i,context);
        });
    }

    template<class F>
    [[nodiscard]] JobResult runGraph(const JobGraph& graph, F&& callback,
                                     JobPriority priority = JobPriority::Normal, std::stop_token cancel = {}) {
        auto call = [&](size_t i, const JobContext& context) { callback(i,context); };
        return schedule({},&graph,priority,cancel,&call,[](void* data,size_t i,const JobContext& context) {
            (*static_cast<decltype(call)*>(data))(i,context);
        });
    }

    // Large independent batches use a bounded number of dynamic lanes.
    // The queue is touched per lane, not once per item.
    template<class F>
    [[nodiscard]] JobResult parallelFor(size_t count, F&& callback,
                                        JobPriority priority = JobPriority::Normal, std::stop_token cancel = {}) {
        if (count > SIZE_MAX-maxJobs) throw std::length_error("Job index range exhausted");
        std::array<uint64_t,maxJobs> parents{};
        const auto limit = concurrency();
        const size_t lanes = count < limit ? count : limit;
        std::atomic_size_t next{lanes};
        return run(std::span<const uint64_t>(parents.data(),lanes),[&](size_t i, const JobContext& context) {
            while (i < count && !context.cancelled()) {
                callback(i,context);
                if (lanes == count) break;
                i = next.fetch_add(1,std::memory_order_relaxed);
            }
        },priority,cancel);
    }

    // May run concurrently with submitters. Stops admission, requests
    // cancellation, waits for admitted groups and joins helpers. The owner
    // must keep the scheduler alive until all calling threads have returned.
    void shutdown();

private:
    struct State;
    std::unique_ptr<State> state;
    using Call = void(*)(void*, size_t, const JobContext&);
    JobResult schedule(std::span<const uint64_t>,const JobGraph*,JobPriority,const std::stop_token&,void*,Call);
};

} // namespace cosmic
