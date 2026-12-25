#pragma once

#include "Device.hpp"

namespace cosmic::vk {

// Slots are reserved only after queue submission. The ring belongs to
// the renderer and survives a change of scene or geometry library.
class PickStream {
public:
    struct Entry {
        PickResult result;
        bool ready{};
    };
    static void validatePosition(const PickRequest& request);
    void validate(const PickRequest& request, size_t earlier = 0) const;
    Entry* submit(PickResult result);
    std::optional<PickResult> poll();

private:
    std::array<Entry,Renderer::maxPendingPicks> entries{};
    size_t head{}, count{};
};

class Picking {
public:
    static bool supported(VkPhysicalDevice gpu);
    void init(Device& device, VkPipelineLayout layout,std::span<const Draw> draws);
    void destroy(Device& device);

    struct Frame {
        Image ids, depth;
        Buffer readback;
        std::optional<CameraFrame> camera;
        glm::mat4 projection{};
        std::vector<uint32_t> visible;
        PickResult metadata{};
        PickStream::Entry* pending{};

        void prepare(Device& device, VkExtent2D extent, const View& view, const RenderScene& world,
                     std::span<const Draw> draws, uint64_t geometryRevision, SceneStats& stats);
        void copy(VkCommandBuffer cmd) const;
        void read(Device& device, PickResult& result) const;
        void resolve(Device& device);
        void destroy(Device& device);
    };
    void record(VkCommandBuffer cmd, const Frame& frame, VkPipelineLayout layout,
                VkDescriptorSet textures, VkDescriptorSet scene, VkBuffer vertices, VkBuffer indices,
                std::span<const Draw> draws) const;

private:
    std::array<VkPipeline,3> pipelines{};
    bool pull{};
};

} // namespace cosmic::vk
