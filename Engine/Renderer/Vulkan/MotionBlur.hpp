#pragma once

#include "Device.hpp"

namespace cosmic::vk {

// Previous unjittered pose for a centered shutter, independent of the
// temporal histories. A still frame can supply its own camera trajectory.
struct ExposureMotion {
    glm::mat4 previous{1};
    glm::vec3 eye{};
    float fraction{};
    glm::vec2 jitterDelta{}, sampleOffset{};
    glm::uvec2 raster{};
    bool fromGeometry{};

    static void validate(const Shutter& shutter);
    static ExposureMotion prepare(const View& view, VkExtent2D extent, bool deferred, bool temporal,
                                  const glm::mat4& previous, glm::vec3 oldEye, uint32_t phase,
                                  VkExtent2D raster = {}, bool scaled = false);
    static glm::mat4 reproject(const View& view, VkExtent2D extent, const glm::mat4& previous);
};

struct MotionTargets {
    Image tiles, neighborhood, result;
    VkExtent2D grid{};
    void allocate(TargetBatch& device, VkExtent2D size);
    void destroy(Device& device);
};

class MotionBlur {
public:
    explicit operator bool() const { return resolve != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, uint32_t frames, RayQuality quality);
    VkDescriptorSet allocate(Device& device) const;
    void bind(Device& device, VkDescriptorSet set, VkSampler sampler, const MotionTargets& targets,
              const Image& scene, const Image& velocity) const;
    void record(VkCommandBuffer cmd, VkDescriptorSet set, uint32_t operation,
                VkExtent2D size, const MotionTargets& targets, const View& view,
                const ExposureMotion& motion) const;
    void destroy(Device& device);
private:
    uint32_t samples{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline reduce{}, dilate{}, resolve{};
};

} // namespace cosmic::vk
