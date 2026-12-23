#pragma once

#include "Device.hpp"
#include <Renderer/ImageStorage.hpp>

namespace cosmic::vk {

// Describe all targets before binding memory. History and dedicated-only
// images keep regular VMA allocations. Aliased allocations belong to the
// viewport and outlive all of their image objects.
class TargetBatch {
public:
    explicit TargetBatch(Device& owner)
        : gpu(owner), cameraFormat(owner.cameraFormat), limits(owner.limits) {}
    void image(Image& out, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
               VkSampleCountFlagBits samples, uint32_t levels = 1, uint32_t depth = 1);
    void transient(const Image& target, const rg::Lifetime& lifetime, size_t start);
    void allocate(std::vector<VmaAllocation>& blocks);

    Device& gpu;
    const VkFormat cameraFormat;
    const VkPhysicalDeviceLimits& limits;

private:
    struct Request {
        Image* target;
        VkImageCreateInfo image;
        size_t first = rg::unused, last = rg::unused;
    };
    void separate(const Request& request);
    std::vector<Request> requests;
};

} // namespace cosmic::vk
