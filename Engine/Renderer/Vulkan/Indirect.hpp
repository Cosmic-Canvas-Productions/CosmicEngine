#pragma once

#include "Device.hpp"

namespace cosmic::vk {

struct IndirectPipeline {
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    visibility::Mode mode = visibility::Mode::Direct;
    bool validate{}, profile{}, packetIds{}, pullRasterUVs{};

    void init(Device& device, RendererOptions options);
    void destroy(Device& device);
    bool inspect() const { return validate || profile; }
    bool supports(const Device& device, size_t count) const;
};

// Each slot retains packet IDs and groups while topology is unchanged.
// Local bounds follow the deformation revision of that slot. Instance
// transforms arrive separately through SceneBuffers.
struct IndirectFrame {
    struct Candidate {
        glm::vec4 lower, upper;
        glm::uvec4 draw;
    };
    static_assert(sizeof(Candidate) == 48);

    VkDescriptorSet set{};
    Buffer commands, readback;
    std::vector<visibility::Batch> groups;

    void prepare(Device& device, const IndirectPipeline& pipeline, const RenderScene& scene,
                 std::span<const Draw> draws, VkBuffer instances, const glm::mat4& camera);
    void dispatch(VkCommandBuffer cmd, const IndirectPipeline& pipeline, uint32_t maxGroups) const;
    void draw(VkCommandBuffer cmd, size_t group, bool pull) const;
    void copyResults(VkCommandBuffer cmd) const;
    void submitted() { pending = true; }
    void invalidate() { sceneId = 0; }
    const Buffer& candidatesBuffer() const { return input; }
    const Buffer& groupsBuffer() const { return ranges; }
    void resolve(Device& device, const IndirectPipeline& pipeline);
    void destroy(Device& device);

private:
    Buffer input, ranges;
    size_t capacity{};
    uint64_t sceneId{}, revision{}, deformation{};
    std::vector<Candidate> candidates;
    std::vector<uint32_t> deformable;
    std::vector<uint8_t> expected;
    visibility::Frustum planes{};
    VkDeviceSize copyBytes{};
    bool compact{}, pending{};

    VkDeviceSize offset(size_t first) const;
    void reserve(Device& device, const IndirectPipeline& pipeline, size_t count);
    void bind(Device& device, VkBuffer instances);
};

} // namespace cosmic::vk
