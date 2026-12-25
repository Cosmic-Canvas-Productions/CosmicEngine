#pragma once

#include "FrameGraph.hpp"

namespace cosmic::vk {
class CameraPrimitives;

RenderPath choosePath(VkPhysicalDevice gpu, VkFormat depthFormat, bool primitiveId, const Geometry& geometry,
                      const ShaderPair& shaders, const RendererOptions& options);
inline bool traceStorage(const VkPhysicalDeviceLimits& limits, const Geometry& geometry, bool software) {
    const uint32_t minimumBuffers = software ? 13 : 11;
    constexpr uint32_t rayImages = Device::materialImages+Device::visibilityImages+1;
    return limits.maxPerStageDescriptorStorageBuffers >= minimumBuffers &&
           limits.maxDescriptorSetStorageBuffers >= minimumBuffers &&
           limits.maxPerStageDescriptorSampledImages >= rayImages &&
           limits.maxDescriptorSetSampledImages >= rayImages &&
           geometry.vertices.size_bytes() <= limits.maxStorageBufferRange &&
           geometry.indices.size_bytes() <= limits.maxStorageBufferRange && geometry.vertices.size() <= UINT32_MAX;
}
VkDescriptorSetLayout createDeferredLayout(Device& device, bool visibility);

// Named per-submission camera inputs. Keep the CPU view state independent
// of the packed flags and field layout used by the shader.
struct DeferredView {
    VkExtent2D extent;
    glm::mat4 current, previous;
    bool history;
    DebugView debug;
    uint32_t iteration, points, phase;
    float gain;
    glm::vec3 previousEye;
    RayQuality quality;
    bool temporal, adaptiveSampling, adaptiveCuts, stationary, moving, cameraMoved;
    float solarTravel, shutter, renderScale;
    glm::uvec4 pose;
    bool textureAges;
    const CameraPrimitives* cameraPrimitives{};
};

// A slot owns its bindings, transform history snapshot and packet table until
// the submission fence signals. Only resize replaces the sampled attachments.
struct DeferredFrame {
    VkDescriptorSet set{};
    Buffer camera, packets;

    void init(Device& device, VkDescriptorPool pool, VkDescriptorSetLayout layout,
              VkBuffer vertices, VkBuffer indices, bool visibility);
    void bindTargets(Device& device, const Targets& targets, const Image& previous);
    void update(Device& device, const RenderScene& scene, std::span<const Draw> draws,
                bool visibility, const DeferredView& view);
    void releasePackets(Device& device);
    void destroy(Device& device);

private:
    bool ambient{};
    size_t capacity{};
    uint64_t sceneId{}, revision{};
    uint32_t cameraRows{};
    bool primary{};
};

} // namespace cosmic::vk
