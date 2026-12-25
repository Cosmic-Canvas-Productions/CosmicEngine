#pragma once

#include <Renderer/FrameProgram.hpp>
#include "Device.hpp"

namespace cosmic::vk {
class PipelineBatch;

// One immutable program per renderer binding. Each camera keeps a distinct
// sampled output for both in-flight slots, including lazily created views.
class FrameEffect {
public:
    explicit FrameEffect(Device& owner) : device(owner) {}
    FrameEffect(const FrameEffect&) = delete;
    FrameEffect& operator=(const FrameEffect&) = delete;
    ~FrameEffect();
    void init(PipelineBatch& batch,const FrameProgram& program,uint32_t frames);
    void bind(uint32_t slot,VkSampler sampler,VkImageView source,VkImageView previous) const;
    void record(VkCommandBuffer cmd,uint32_t slot,VkImageView output,VkExtent2D extent,
                const View& view,bool history) const;
private:
    Device& device;
    Buffer code;
    uint32_t count{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSet> sets;
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
};
} // namespace cosmic::vk
