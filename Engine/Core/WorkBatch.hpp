#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace cosmic {

// Synchronous parallel-for for independent jobs. The caller takes part,
// and no job can outlive run(), even if one of the jobs throws. Reuse an
// instance for successive batches. Concurrent or recursive run is invalid.
class WorkBatch final {
public:
    explicit WorkBatch(unsigned concurrency);
    ~WorkBatch();
    unsigned concurrency() const noexcept;
    void run(size_t count, std::function<void(size_t)> job);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace cosmic
