#pragma once

#include "SoftwareWorld.hpp"

namespace cosmic::vk {

// Each CPU upload belongs to a fenced frame. Current and previous poses
// live on the GPU and advance in graphics submission order.
struct PoseFrame {
    Buffer upload, joints;
    VkDescriptorSet set{};
    bool changed{};
};

class DeformationStream {
public:
    void init(const Geometry& geometry);
    void selectSkin(const Device& device, bool allowGpu, bool packedHistory);
    void initSkin(Device& device, PipelineBatch& batch, uint32_t frames);
    void initFrame(Device& device, PoseFrame& frame, VkBuffer vertices) const;
    void destroy(Device& device);
    explicit operator bool() const { return bool(layout); }
    Device::StaticUpload stream(Buffer& buffer, std::span<const Vertex> vertices, VkBufferUsageFlags usage) const;
    glm::uvec4 parameters(const PoseFrame& frame, bool sharedMotion = false) const;
    void prepare(Device& device, PoseFrame& frame, const RenderScene& scene, const SoftwareWorld& cpu);
    void record(VkCommandBuffer cmd, const PoseFrame& frame, VkBuffer vertices, const SoftwareWorld& cpu) const;
    void submitted(const PoseFrame& frame, const RenderScene& scene, SceneStats& stats);

private:
    std::shared_ptr<const DeformationLayout> layout;
    VkDeviceSize first{}, rest{}, bytes{};
    uint64_t sceneId{}, revision{};
    VkDeviceSize directBytes{};
    bool gpu{}, packed{}, historyInitialized{};
    VkPipeline skin{};
    VkPipelineLayout skinLayout{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    Buffer weights, work;
    uint32_t groups{}, initialGroups{};
    std::vector<uint32_t> direct;
    std::vector<VkBufferCopy> remember, updates, regions;
    std::vector<HierarchyNode> nodes;
};

} // namespace cosmic::vk
