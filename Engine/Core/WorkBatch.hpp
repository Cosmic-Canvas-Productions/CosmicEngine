#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace cosmic {

class JobScheduler;
enum class JobPriority : uint8_t;

// Synchronous parallel-for for independent jobs. The caller takes part,
// and no job can outlive run(), even if one of the jobs throws. Reuse an
// instance for successive batches. A dedicated team rejects overlap.
class WorkBatch final {
public:
    explicit WorkBatch(unsigned concurrency);
    // Non-owning adapter for the shared team. Concurrent callers may
    // submit independent batches. Recursion, saturation or shutdown
    // throws before starting the conflicting batch. The pool must outlive
    // this adapter and its callers.
    WorkBatch(JobScheduler& scheduler, JobPriority priority);
    ~WorkBatch();
    unsigned concurrency() const noexcept;
    void run(size_t count, std::function<void(size_t)> job);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace cosmic
