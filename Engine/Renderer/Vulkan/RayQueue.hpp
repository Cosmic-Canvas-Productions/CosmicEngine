#pragma once

#include "Device.hpp"
#include <algorithm>
#include <optional>

namespace cosmic::vk {

class PassProfiler;

// Shader spans belong to the caller only during startup. A dry scene
// can first need a wet gather in either material profile. Keep both
// handles alive for overlapping cameras and submissions.
class GatherProgram {
public:
    void defer(std::span<const uint32_t> shader, bool masked) {
        specialized=masked;
        source.assign(shader.begin(),shader.end());
    }
    VkPipeline& initial(std::span<const uint32_t> shader, bool masked) {
        if (masked) defer(shader,true);
        return primary;
    }
    void prepare(bool full, auto enqueue) {
        auto& pipeline=full && specialized ? expanded : primary;
        if (!pipeline && !source.empty()) enqueue(pipeline,std::span<const uint32_t>(source));
    }
    // Called after the batch joins. A failed build can retry missing
    // handles without replacing those already in use.
    void compiled() {
        if (primary && (!specialized || expanded)) std::vector<uint32_t>().swap(source);
    }
    explicit operator bool() const { return primary || expanded; }
    VkPipeline select(bool full) const {
        const auto pipeline=full && specialized ? expanded : primary;
        if (!pipeline && !source.empty()) throw std::logic_error("Gather material profile was not prepared");
        return pipeline;
    }
    void destroy(Device& device) {
        vkDestroyPipeline(device.handle,primary,nullptr);
        vkDestroyPipeline(device.handle,expanded,nullptr);
    }

private:
    VkPipeline primary{}, expanded{};
    bool specialized{};
    std::vector<uint32_t> source;
};

// A viewport owns one scratch list. The total allocation stays within
// the previous two-slot budget, even for narrow or panoramic targets.
struct RayQueue {
    static constexpr uint32_t width = 2048, height = 1024;
    // GroupedGather.slang embeds both budgets in the local x field.
    // Tile reuse additionally relies on a 16x16-aligned origin.
    static_assert(width <= (1u << 14) && height <= (1u << 16) && width%16 == 0 && height%16 == 0);
    static constexpr uint32_t capacity(VkExtent2D extent) {
        const uint32_t budget = 2 * std::min(width,extent.width) * std::min(height,extent.height);
        return uint32_t(std::min<VkDeviceSize>(budget,VkDeviceSize(extent.width)*extent.height));
    }
    static constexpr VkDeviceSize headerBytes = 6 * sizeof(uint32_t);
    static constexpr VkBufferUsageFlags usage(bool statistics,uint32_t timestampBits) {
        return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
               (statistics && timestampBits ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : 0u);
    }
    static constexpr VkDeviceSize bytes(VkExtent2D extent) {
        return headerBytes + 8ull * capacity(extent);
    }
    static constexpr VkExtent2D region(VkExtent2D extent) {
        // Spend the same allocation on fewer, full-width dispatches. Only
        // the final partial workgroup can cross a viewport boundary.
        if (extent.width && extent.width <= (1u << 14)) {
            const auto rows = std::min(1u << 16,capacity(extent)/extent.width);
            if (rows == extent.height) return extent;
            if (rows >= 16) return {extent.width, rows/16*16};
        }
        // Very wide or short views can require horizontal tiling.
        return {width,height};
    }

    // groupedCS indexes the whole queue as y * (256 * 64) + x.
    // A view can fill several million slots at a cut. Keep that layout,
    // its sample seeds and its retry counters, but bound each compute
    // launch. DispatchBase supplies absolute group coordinates.
    static constexpr uint32_t lanes = 64, rowGroups = 256, batchRows = 4;
    static constexpr void gatherDispatches(uint32_t pixels, auto issue) {
        const auto groups = (pixels + lanes - 1) / lanes;
        const auto rows = groups / rowGroups;
        for (uint32_t y = 0; y < rows; y += batchRows)
            issue(y,rowGroups,std::min(rows-y,batchRows));
        if (const auto tail = groups % rowGroups) issue(rows,tail,1u);
    }

    static bool supported(const Device& device, const RayShaders& shaders, uint32_t sceneBuffers);
    explicit operator bool() const { return layout != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> sets,
              const RayShaders& shaders, std::optional<RenderProfile> profile);
    void prepare(PipelineBatch& batch, std::optional<RenderProfile> profile, bool full, bool layered, bool wet);
    void compiled();
    void record(VkCommandBuffer cmd, VkExtent2D extent, VkBuffer work, const glm::mat4& camera, const View& view,
                std::span<const VkDescriptorSet> sets, bool layered, bool fullMaterials,
                PassProfiler* detail=nullptr) const;
    void destroy(Device& device);

private:
    VkPipelineLayout layout{};
    FaultTracker* checkpoints{};
    bool pairedSheets{};
    VkPipeline classify{};
    GatherProgram broad, base, sheet, film, sharp, sharpSheet, coat;
};

} // namespace cosmic::vk
