#pragma once

#include "Device.hpp"
#include <Renderer/RenderScene.hpp>
#include <Renderer/Lighting.hpp>
#include <vector>

namespace cosmic::vk {

// Each viewport accumulates independent scene-linear radiance.
struct PathHistory {
    uint32_t samples{};
    void validateExposure(const PathSettings& settings, const ExposureSlice& slice, bool history) const;
    void prepare(const PathSettings& settings, const RenderScene& world, const View& view,
                 const glm::mat4& current, bool history, const glm::mat4& prior, float shutter);
    void submitted(const PathSettings& settings, const RenderScene& world, const View& view);

    uint64_t revision{};
    std::optional<ExposureSlice> lastSlice;
    glm::mat4 previous{1}, previousShutter{1};
    float previousDuration{};
    glm::vec2 optics{};
    Iris iris{};
    LightState illumination;
    Fog fog{};
    float stops{}, ratio = 1;
};

// All viewports of a geometry binding share one reference integrator.
struct PathTracer {
    VkPipeline pipeline{};
    VkPipelineLayout computeLayout{};
    PathSettings settings;

    void init(Device& device, PipelineBatch& batch, VkPipelineLayout layout, std::span<const uint32_t> shader, PathSettings options,
              bool requested, std::span<const VkDescriptorSetLayout> computeSets = {});
    bool available() const noexcept { return pipeline || !program.empty(); }
    void ensure(Device& device, VkPipelineLayout layout);
    void record(VkCommandBuffer cmd, VkPipelineLayout layout, VkExtent2D extent, VkImageView output,
                const glm::mat4& camera, const View& view, std::span<const VkDescriptorSet> sets,
                const PathHistory& history) const;
    void save(Device& device, VkImage accumulation, VkExtent2D extent,
              const PathHistory& history, const char* filename) const;
    void destroy(Device& device);

private:
    // ShaderPair spans need only outlive init(). Keep the selected variant
    // until the first request, including across a failed driver call.
    std::vector<uint32_t> program;
    void enqueue(PipelineBatch& batch, VkPipeline& target, VkPipelineLayout layout,
                 std::span<const uint32_t> shader) const;
};

} // namespace cosmic::vk
