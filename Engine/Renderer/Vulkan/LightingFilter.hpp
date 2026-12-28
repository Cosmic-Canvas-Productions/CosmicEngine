#pragma once

#include "RayQueue.hpp"
#include <array>

namespace cosmic::vk {

enum class FilterStep : uint32_t { Gather, Direct, Reproject, Blur1, Blur2, Blur4, Blur8 };

struct LightTargets {
    // Reuse the raw slots for alternate spatial iterations. Only the four
    // temporal outputs are read by the next frame.
    std::array<Image, 3> raw, filtered;
    std::array<Image, 4> history;

    void allocate(TargetBatch& device, VkExtent2D extent, bool grouped);
    void bind(Device& device, VkDescriptorSet set, const LightTargets& prior, VkBuffer work) const;
    void destroy(Device& device);
};

struct LightingFilter {
    static constexpr uint32_t bindingCount = 14;
    std::array<GatherProgram, 7> pipelines{};
    GatherProgram gatherFilm, gatherDirectFilm;
    bool split() const { return bool(pipelines[size_t(FilterStep::Direct)]); }
    RayQueue queue;
    bool thinSheets{};
    explicit operator bool() const { return queue || pipelines[0]; }
    void init(Device& device, PipelineBatch& batch, VkPipelineLayout layout, const RayShaders& shaders,
              std::optional<RenderProfile> profile, bool diagnostics);
    void prepare(Device& device, VkPipelineLayout layout, bool fullMaterials, bool wet, unsigned workers);
    void record(VkCommandBuffer cmd, FilterStep step, VkPipelineLayout layout, VkExtent2D extent,
                const LightTargets& targets, const glm::mat4& camera, const View& view,
                std::span<const VkDescriptorSet> sets, VkBuffer work, uint32_t sunCells, bool fullMaterials,
                PassProfiler* detail=nullptr) const;
    void destroy(Device& device);

private:
    std::optional<RenderProfile> specialized;
    std::optional<bool> loggedFull;
    bool report{};
};
} // namespace cosmic::vk
