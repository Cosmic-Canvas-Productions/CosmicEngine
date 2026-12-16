#pragma once

#include "Device.hpp"
#include <UI/Canvas.hpp>

namespace cosmic::vk {

// Each frame slot owns its descriptors and uploads until its fence signals.
struct CanvasFrame {
    struct Region { uint64_t token{}; uint32_t offset{}; };
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    Buffer quads,masks;
    uint32_t quadBytes{},maskBytes{},count{};
    std::vector<Region> uploaded;

    void destroy(Device& device) noexcept;
};

class CanvasPass {
public:
    void prepare(Device&,CanvasFrame&,VkExtent2D,VkFormat,const ui::Presentation&);
    void record(VkCommandBuffer,const CanvasFrame&,VkExtent2D,bool manualGamma) const;
    void destroy(Device&) noexcept;
private:
    VkDescriptorSetLayout inputs{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkFormat format=VK_FORMAT_UNDEFINED;
    void ensurePipeline(Device&,VkFormat);
    void ensureBuffers(Device&,CanvasFrame&,uint32_t quads,uint32_t masks);
};

} // namespace cosmic::vk
