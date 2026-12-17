#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace cosmic::vk::pipeline_jobs {

// Optional diagnostic sink for startup and replacement batches. It is
// selected on the joining thread, never by process-wide environment.
// No Vulkan handles or shader pointers escape into the observer.
class Probe {
public:
    virtual void batch(size_t jobs, unsigned workers, uint32_t vendor, uint32_t device, uint32_t driver,
                       std::span<const uint8_t> cacheId) = 0;
    // May run concurrently. Job IDs are assigned before the work sort.
    virtual void begin(size_t id, std::string_view label, bool compute, uint64_t first, uint64_t second) = 0;
    virtual void end(size_t id, bool success) noexcept = 0;
protected:
    ~Probe() = default;
};

// Construct and destroy on one thread. The observer outlives the scope.
// finish() joins every worker before returning, including on failure.
class Observe {
public:
    explicit Observe(Probe& sink) noexcept;
    ~Observe();
    Observe(const Observe&) = delete;
    Observe& operator=(const Observe&) = delete;
    static Probe* active() noexcept;
private:
    Probe* previous;
};

} // namespace cosmic::vk::pipeline_jobs
