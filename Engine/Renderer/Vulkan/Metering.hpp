#pragma once

#include "Device.hpp"

namespace cosmic::vk {

struct MeterFrame {
    Buffer histogram, result;
    VkDescriptorSet set{};
    glm::vec4 read(Device& device) const;
    void destroy(Device& device);
};

class Metering {
public:
    explicit operator bool() const { return adapt != VK_NULL_HANDLE; }
    void init(Device& device, PipelineBatch& batch, uint32_t frames);
    void allocate(Device& device, MeterFrame& frame) const;
    void bind(Device& device, const MeterFrame& frame, const Image& source, const MeterFrame& previous) const;
    void record(VkCommandBuffer cmd, const MeterFrame& frame, uint32_t step, VkExtent2D extent,
                const View& view, bool resetHistory) const;
    void destroy(Device& device);
    static void validate(const ExposureMeter& meter, float delta);
private:
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline clear{}, histogram{}, adapt{};
};
} // namespace cosmic::vk
