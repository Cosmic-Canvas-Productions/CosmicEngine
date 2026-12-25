#pragma once
#include "Device.hpp"
#include <Renderer/TextureQueue.hpp>

namespace cosmic::vk {
class PipelineBatch;

// Per-camera visibility samples use an existing frame fence. No transfer
// queue, atomics or wait on the current GPU submission are required.
class TextureFeedback {
public:
    struct Frame {
        VkDescriptorSet set{};
        Buffer readback;
        uint32_t width{};
        VkExtent2D raster{}, tiles{};
        size_t capacity{};
        CameraPose pose{};
        glm::vec4 viewport{0,0,1,1};
        uint64_t scene{}, topology{}, visibility{};
        float mipGap{};
        bool cut{};
        void resolve(Device& device, streaming::Feedback& result, const RenderScene& world,
                     std::span<const Draw> draws, uint32_t layers);
        void prepare(Device& device, VkExtent2D extent);
        void submitted(const RenderScene& world, const View& view);
    };

    static bool supported(const Device& device);
    void init(Device& device, PipelineBatch& batch, VkDescriptorSetLayout scene,
              VkDescriptorSetLayout deferred, const Geometry& geometry);
    void allocate(Device& device, VkDescriptorPool pool, Frame& frame);
    void record(VkCommandBuffer cmd, const Frame& frame, VkDescriptorSet scene, VkDescriptorSet deferred,
                const glm::mat4& projection) const;
    void destroy(Device& device);
    explicit operator bool() const { return bool(pipeline); }

private:
    VkDescriptorSetLayout output{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    float tailSide{}, anisotropy{}, mipGap{};
};
} // namespace cosmic::vk
