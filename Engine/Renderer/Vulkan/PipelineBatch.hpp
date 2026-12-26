#pragma once

#include "Device.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace cosmic::vk {

namespace pipeline_jobs {
class Probe;
struct Job {
    size_t bytes;
    std::function<void()> build;
};

// Every job has a unique output. Completion (including failure) joins all
// workers before the owner can release any layout, cache or shader storage.
unsigned execute(std::span<Job> jobs, unsigned workers);
} // namespace pipeline_jobs

// Scoped to construction or a live effect change. Shader spans refer to the caller's
// original bytecode, while temporary attachment format lists are copied.
// Job labels must survive until finish(), just like the shader bytecode.
class PipelineBatch {
public:
    explicit PipelineBatch(Device& owner) : device(owner) {}
    void graphics(VkPipeline& out, VkPipelineLayout layout, VkFormat format, ShaderPair shaders,
                  Raster pass, std::span<const VkFormat> targets = {}, std::string_view label = {},
                  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                  std::optional<RenderProfile> fragmentProfile = {});
    void compute(VkPipeline& out, VkPipelineLayout layout, std::span<const uint32_t> shader,
                 std::string_view label, VkPipelineCreateFlags flags = 0,
                 std::optional<RenderProfile> profile = {});
    void finish(unsigned workers, bool profile);

private:
    Device& device;
    pipeline_jobs::Probe* observer{};
    std::vector<pipeline_jobs::Job> jobs;
};
} // namespace cosmic::vk
