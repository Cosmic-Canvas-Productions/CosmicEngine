#pragma once

#include "SoftwareWorld.hpp"

namespace cosmic::vk {

// Each CPU upload belongs to a fenced frame. Current and previous poses
// live on the GPU and advance in graphics submission order.
struct PoseFrame {
    Buffer upload, joints, tasks;
    VkDescriptorSet set{};
    VkBuffer taskBinding{};
    bool changed{};
};

class DeformationStream {
public:
    void init(const Geometry& geometry);
    void selectSkin(const Device& device, bool allowGpu, const ShaderPair& shaders);
    void initSkin(Device& device, PipelineBatch& batch, uint32_t frames);
    void initFrame(Device& device, PoseFrame& frame, VkBuffer vertices) const;
    void destroy(Device& device);
    explicit operator bool() const { return bool(layout); }
    Device::StaticUpload stream(Buffer& buffer, std::span<const Vertex> vertices, VkBufferUsageFlags usage) const;
    glm::uvec4 parameters(const PoseFrame& frame, bool sharedMotion = false) const;
    void prepare(Device& device, PoseFrame& frame, const RenderScene& scene,
                 std::span<const Draw> draws, const SoftwareWorld& cpu);
    void record(VkCommandBuffer cmd, const PoseFrame& frame, VkBuffer vertices, const SoftwareWorld& cpu) const;
    void submitted(const PoseFrame& frame, const RenderScene& scene, SceneStats& stats);

private:
    void selectSections(const RenderScene& scene, std::span<const Draw> draws);
    void schedule(Device& device, PoseFrame& frame);
    void prepareSections(Device& device, PoseFrame& frame, const RenderScene& scene);
    std::shared_ptr<const DeformationLayout> layout;
    VkDeviceSize first{}, rest{}, bytes{};
    uint64_t sceneId{}, revision{};
    uint64_t visibleRevision{}, visibilityRevision{}, topologyRevision{};
    VkDeviceSize directCapacity{}, directBytes{};
    bool gpu{}, packed{}, planar{}, historyInitialized{}, deferred{};
    // Only submitted() advances uploaded or retire. write describes
    // the proposed update, visible is shared across all camera slots.
    struct SectionState {
        uint64_t uploaded{};
        bool retire{true}, visible{}, write{};
    };
    std::vector<SectionState> sections;
    uint64_t selectionScene{}, selectionVisibility{}, selectionTopology{};
    VkPipeline skin{};
    VkPipelineLayout skinLayout{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    Buffer weights, work;
    uint32_t groups{}, initialGroups{}, jointCount{};
    // Task intervals are immutable. Reuse the CPU recording scratch
    // between command buffers, keeping all mapped uploads frame-local.
    struct Run { uint32_t first, count; bool historyOnly; };
    struct Offset { uint32_t group, copy; };
    struct JointCopy { uint32_t first, slot, count; };
    std::vector<Offset> offsets;
    std::vector<JointCopy> copies;
    std::vector<Run> runs;
    uint32_t skinned{};
    VkDeviceSize jointBytes{}, taskBytes{};
    std::vector<glm::uvec4> taskList;
    std::vector<VkBufferCopy> remember, updates, regions;
    std::vector<HierarchyNode> nodes;
};

} // namespace cosmic::vk
