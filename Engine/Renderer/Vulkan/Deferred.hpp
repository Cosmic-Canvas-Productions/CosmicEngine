#pragma once

#include "FrameGraph.hpp"

namespace cosmic::vk {

RenderPath choosePath(const Device& device, Geometry geometry, ShaderPair shaders, RendererOptions options);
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
};

} // namespace cosmic::vk
