#pragma once
#include "Device.hpp"
#include <array>

namespace cosmic::vk {
struct Targets;
struct DeferredFrame;

struct VolumeTargets {
    Image scattering, integrated, composite;
    VkExtent3D size{};
    void allocate(TargetBatch& device, VkExtent2D extent, uint32_t tile);
    void destroy(Device& device);
};

struct Volumetrics {
    static bool supported(const Device& device);
    static void validate(const Fog& fog);
    void init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> layouts, bool cache, RayQuality quality,
                uint32_t frameCount, bool software, bool voxelLighting);
    VkDescriptorSet allocate(Device& device) const;
    void bind(Device& device, VkDescriptorSet set, VkSampler sampler, const Targets& targets,
              const VolumeTargets& previous, const DeferredFrame& deferred, VkBuffer vertices, VkBuffer indices) const;
    void record(VkCommandBuffer cmd, uint32_t step, std::span<const VkDescriptorSet> sets,
                VkExtent2D extent, const VolumeTargets& targets, const View& view, DebugView debug) const;
    void destroy(Device& device);
    explicit operator bool() const { return bool(inject); }
    uint32_t tile{};

private:
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline bounds{}, inject{}, integrate{}, resolve{};
    bool traced{};
};

} // namespace cosmic::vk
