#pragma once

#include "Device.hpp"
#include <Renderer/RenderScene.hpp>

namespace cosmic::vk {
class PipelineBatch;
class WorkingLayers;

// Persistent world-space data. Reuse across cameras and resize. The
// frame graph publishes the new field together with its sun projection.
class VoxelLighting {
public:
    struct Region {
        glm::vec4 origin{}, scale{};
        bool operator==(const Region&) const = default;
    };
    struct Plan {
        Region region;
        glm::vec4 focus{};
        uint64_t scene{}, placement{}, pose{};
        bool restore{}, unchanged{}, propagate{};
        uint32_t destination{}, phase{};
    };
    static bool supported(const Device& device, const Geometry& geometry, const VoxelShaders& shaders);
    explicit VoxelLighting(Device& owner) : device(owner) {}
    VoxelLighting(const VoxelLighting&) = delete;
    ~VoxelLighting();
    void allocate(const Geometry& geometry);
    size_t lightLimit(bool shadows) const;
    bool reserveLights(size_t count,bool shadows,VkDescriptorSet material);
    explicit operator bool() const { return field.handle != VK_NULL_HANDLE; }
    VkBuffer data() const { return field.handle; }
    void init(PipelineBatch& batch, const VoxelShaders& shaders, VkDescriptorSetLayout materialLayout,
              VkDescriptorSetLayout sceneLayout, const Geometry& geometry, VkBuffer vertices, VkBuffer indices);
    Plan prepare(RenderScene& scene, bool reset, bool continuous,glm::vec4 focus);
    bool needsSettle() const { return previous.propagate; }
    bool lampsChanged(const Lighting& lighting) const;
    void submitted(const Plan& plan, const Lighting& lighting);
    void capture(VkCommandBuffer cmd, VkDescriptorSet material, VkDescriptorSet scene, const Plan& plan,
                 std::span<const Draw> draws, const WorkingLayers& working) const;
    void illuminate(VkCommandBuffer cmd, VkDescriptorSet material, VkDescriptorSet scene, const Plan& plan,
                    bool localShadows) const;

private:
    Device& device;
    Plan previous;
    std::vector<PointLight> lamps;
    size_t visibilityPages=1;
    std::vector<double> lastTravel, nextTravel;
    std::shared_ptr<const DeformationLayout> shapes;
    Buffer field;
    float mip{};
    VkDescriptorSetLayout streams{};
    VkDescriptorPool pool{};
    VkDescriptorSet buffers{};
    VkPipelineLayout layout{};
    VkPipeline clear{}, voxelize{}, integrate{};
};
} // namespace cosmic::vk
