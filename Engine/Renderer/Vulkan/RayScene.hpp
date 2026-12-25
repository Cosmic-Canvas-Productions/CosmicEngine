#pragma once

#include "Device.hpp"
#include "RayPartitions.hpp"
#include "SoftwareWorld.hpp"
#include <Renderer/RenderScene.hpp>
#include <algorithm>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace cosmic::vk {

struct Acceleration {
    Buffer storage;
    VkAccelerationStructureKHR handle{};
    VkDeviceAddress address{};
    VkDeviceSize scratchSize{}, updateScratch{}, bytes{};
    void destroy(Device& device);
};

struct RayMesh {
    MeshRange range;
    Acceleration bottom;
    uint32_t primitive{}, projection=UINT32_MAX;
    bool projected() const { return projection!=UINT32_MAX; }
    VkDeviceSize projectedBytes() const { return projected() ? VkDeviceSize(range.indexCount)*3*sizeof(float) : 0; }
    bool submitted{}, dynamic{};
    uint64_t sceneId{}, revision{};
    // A mesh can occur in many draw packets. Validate the remembered
    // slot against this prepare's list, which also handles a retry after
    // failed acquisition or another camera submitting in between.
    uint32_t pendingIndex{};
    bool enqueue(std::vector<RayMesh*>& work) {
        if (pendingIndex < work.size() && work[pendingIndex] == this) return false;
        pendingIndex = uint32_t(work.size());
        work.push_back(this);
        return true;
    }
    VkDeviceSize scratch() const { return submitted ? bottom.updateScratch : bottom.scratchSize; }
};

// Build several structures in parallel up to the batch budget, but a
// single build or refit must always fit. Reuse the same arena for the
// top level after the last batch barrier.
struct RayScratch {
    static constexpr VkDeviceSize batchBudget = 64ull << 20;
    VkDeviceSize largest{}, sum{};
    void add(VkDeviceSize bytes) {
        largest = std::max(largest,bytes);
        sum += bytes;
    }
    VkDeviceSize capacity(VkDeviceSize alignment) const {
        return std::max(largest,std::min(sum,batchBudget)) + alignment;
    }
};

// A submitted hierarchy is read-only. Each camera keeps its reference
// until its own fence signals, including a view skipped on later ticks.
// The software backend stores both its tree and instances in the buffer.
struct RaySnapshot {
    explicit RaySnapshot(Device& device) : owner(device) {}
    RaySnapshot(const RaySnapshot&) = delete;
    RaySnapshot& operator=(const RaySnapshot&) = delete;
    ~RaySnapshot();

    Device& owner;
    Acceleration top;
    Buffer instances;
    uint32_t capacity{}, instanceCount{};
    uint64_t sceneId{}, revision{}, instanceRevision{};
    // Only the hardware path retains this subset. Mesh addresses are
    // stable after a successful reservation or submission. Failed builds
    // drop all references before returning their new allocations.
    std::vector<RayMesh*> deforming;
    // A flat instance cannot share an object-space BLAS with other
    // placements. Own its projected geometry until this snapshot's
    // fence signals. A deque preserves pointers during a growing batch.
    struct Projection { RayMesh mesh{}; glm::mat4 world{1}; };
    std::deque<Projection> projected;
};

struct RayFrame {
    VkDescriptorSet set{};
    std::shared_ptr<RaySnapshot> snapshot;
    Buffer scratch;
    VkDeviceSize scratchBytes{}, reusableBytes{}, projectionBytes{};
    uint64_t scratchScene{}, scratchTopology{};
    uint32_t count{};
    bool dirty{}, wroteInstances{};
    std::vector<RayMesh*> pending;
    std::vector<uint64_t> newMeshes;
    void destroy(Device& device);
};

class RayScene {
public:
    void init(Device& device, VkBuffer vertices, VkBuffer indices, const Geometry& geometry, uint32_t frames,
              bool cache, uint32_t filterImages, bool software, bool grouped, Buffer& distribution,
              bool partitionedTriangles,GeometryUpload* pending=nullptr);
    static void uploadSky(Device& device,const Environment& source,Buffer& destination,GeometryUpload* pending=nullptr);
    void bindSky(Device& device,RayFrame& frame,VkBuffer distribution) noexcept;
    void initFrame(Device& device, RayFrame& frame);
    void bindPrevious(Device& device, RayFrame& frame, VkImageView previous, VkImageView current);
    // Hold newly allocated bottom levels until the entire frame has
    // either reached the queue or completed an explicit preflight.
    struct MeshReservation {
        RayScene& owner;
        RayFrame& frame;
        void retain() noexcept { frame.newMeshes.clear(); }
        ~MeshReservation();
    };

    void prepare(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws);
    void record(Device& device, VkCommandBuffer cmd, const RayFrame& frame) const;
    void submitted(RayFrame& frame, const RenderScene& scene, SceneStats& stats);
    void destroy(Device& device);
    const SoftwareWorld& softwareWorld() const { return cpu; }
    const RaySnapshot* spareSnapshot() const { return spare.get(); }
    VkDescriptorSetLayout layout{};

private:
    bool useSubmitted(Device& device, RayFrame& frame, const RenderScene& scene);
    void bindWorld(Device& device, RayFrame& frame);
    void writeInstances(Device& device, RayFrame& frame, const RenderScene& scene, std::span<const Draw> draws,
                        RayScratch& work);
    std::weak_ptr<RaySnapshot> submittedWorld;
    std::shared_ptr<RaySnapshot> spare;
    VkAccelerationStructureGeometryKHR triangles(MeshRange range,bool projected=false,
                                                  VkDeviceAddress positions=0) const;
    void prepareProjection(Device& device);
    void project(Device& device,VkCommandBuffer cmd,const RaySnapshot::Projection& item,
                 VkDeviceAddress positions) const;
    VkPipeline projectionPipeline{};
    VkPipelineLayout projectionLayout{};
    VkDescriptorPool pool{};
    VkDeviceAddress vertices{}, indices{};
    uint32_t maxVertex{};
    std::unordered_map<uint64_t, RayMesh> meshes;
    VkBuffer skyDistribution{}; // Owned by this binding's lighting maps.
    RayPartitions partition;
    RayPartitions::Selection selection;
    uint64_t selectionScene{}, selectionTopology{};
    SoftwareWorld cpu;
    VkDeviceSize totalBytes{};
    uint64_t activeScene{};
};

} // namespace cosmic::vk
