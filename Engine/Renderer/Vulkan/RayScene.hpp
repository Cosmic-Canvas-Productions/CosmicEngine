#pragma once

#include "Device.hpp"
#include "SoftwareWorld.hpp"
#include <Renderer/RenderScene.hpp>
#include <unordered_map>

namespace cosmic::vk {

struct Acceleration {
    Buffer storage;
    VkAccelerationStructureKHR handle{};
    VkDeviceAddress address{};
    VkDeviceSize scratchSize{}, bytes{};
    void destroy(Device& device);
};

struct RayMesh {
    MeshRange range;
    Acceleration bottom;
    uint32_t primitive{};
    bool submitted{}, dynamic{};
    uint64_t sceneId{}, revision{};
};

// The renderer waits for this slot's fence before touching its top level or
// input data. The two slots may reference different world revisions.
struct RayFrame {
    VkDescriptorSet set{};
    Acceleration top;
    Buffer instances, scratch;
    VkDeviceSize scratchBytes{}, reusableBytes{};
    uint32_t capacity{}, count{};
    uint64_t sceneId{}, revision{};
    bool dirty{};
    std::vector<RayMesh*> pending;
    void destroy(Device& device);
};

class RayScene {
public:
    void init(Device& device, VkBuffer vertices, VkBuffer indices, const Geometry& geometry, uint32_t frames,
              bool cache, uint32_t filterImages, bool software, bool grouped, Buffer& distribution);
    void initFrame(Device& device, RayFrame& frame);
    void bindPrevious(Device& device, RayFrame& frame, VkImageView previous, VkImageView current);
    void prepare(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws);
    void record(Device& device, VkCommandBuffer cmd, const RayFrame& frame) const;
    void submitted(RayFrame& frame, const RenderScene& scene, SceneStats& stats);
    void destroy(Device& device);
    const SoftwareWorld& softwareWorld() const { return cpu; }
    VkDescriptorSetLayout layout{};

private:
    VkAccelerationStructureGeometryKHR triangles(MeshRange range) const;
    VkDescriptorPool pool{};
    VkDeviceAddress vertices{}, indices{};
    uint32_t maxVertex{};
    std::unordered_map<uint64_t, RayMesh> meshes;
    VkBuffer skyDistribution{}; // Owned by this binding's lighting maps.
    SoftwareWorld cpu;
    VkDeviceSize totalBytes{};
    uint64_t activeScene{};
};

} // namespace cosmic::vk
