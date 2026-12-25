#pragma once

#include "SoftwareWorld.hpp"

namespace cosmic::vk {
class Materials;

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
    void initSkin(Device& device,PipelineBatch& batch,uint32_t frames,const Geometry& geometry,
                  const Materials& materials,GeometryUpload* pending=nullptr);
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
    void prepareTangents(const RenderScene& scene,size_t section,std::span<const Vertex> posed,std::byte* out);
    void initMorphs(const Geometry& geometry,const Materials& materials);
    void prepareMorph(const RenderScene& scene,size_t section,std::byte* out);
    std::shared_ptr<const DeformationLayout> layout;
    struct MorphRows {
        uint32_t tangents{}, colors{}, uv{};
    };
    std::vector<MorphRows> morphRows;
    struct TangentPart {
        struct Range { uint32_t first,count,destination; };
        std::vector<glm::vec4> rest;
        std::vector<Range> ranges;
    };
    std::vector<TangentPart> tangentParts;
    std::vector<glm::vec4> tangentScratch;
    VkBuffer attributes{};
    uint32_t firstTangent{};
    bool bindTangents{};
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
    struct Offset { uint32_t group, copy, dual; };
    struct JointCopy { uint32_t first, slot, count; };
    // Each distinct oriented joint can be shared by every vertex with
    // the same first influence. The original matrix remains available
    // when the artist also requested a linear contribution.
    struct DualCopy { uint32_t anchor, joint, matrix; };
    std::vector<Offset> offsets;
    std::vector<JointCopy> copies;
    std::vector<DualCopy> dualCopies;
    std::vector<Run> runs;
    uint32_t skinned{}, streamed{};
    VkDeviceSize jointBytes{}, taskBytes{};
    std::vector<glm::uvec4> taskList;
    std::vector<VkBufferCopy> remember, updates, regions, attributeUpdates;
    std::vector<HierarchyNode> nodes;
};

} // namespace cosmic::vk
