#pragma once

#include "Device.hpp"

#include <functional>
#include <span>
#include <vector>

namespace cosmic::vk {

namespace pipeline_jobs {
struct Job {
    size_t bytes;
    std::function<void()> build;
};

// Every job has a unique output. Completion (including failure) joins all
// workers before the owner can release any layout, cache or shader storage.
unsigned execute(std::span<Job> jobs, unsigned workers);
} // namespace pipeline_jobs

// Scoped to renderer construction. Shader spans refer to the caller's
// original bytecode, while temporary attachment format lists are copied.
class PipelineBatch {
public:
    explicit PipelineBatch(Device& owner) : device(owner) {}
    void graphics(VkPipeline& out, VkPipelineLayout layout, VkFormat format, ShaderPair shaders,
                  Raster pass, std::span<const VkFormat> targets = {});
    void compute(VkPipeline& out, VkPipelineLayout layout, std::span<const uint32_t> shader, VkPipelineCreateFlags flags = 0);
    void finish(unsigned workers, bool profile);

private:
    Device& device;
    std::vector<pipeline_jobs::Job> jobs;
};
} // namespace cosmic::vk
