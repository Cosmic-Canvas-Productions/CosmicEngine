#include "TargetBatch.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::vk {

void TargetBatch::image(Image& out, VkExtent2D size, VkFormat format, VkImageUsageFlags usage,
                        VkSampleCountFlagBits samples, uint32_t levels, uint32_t depth) {
    requests.push_back({&out, imageInfo(size, format, usage, samples, levels, depth)});
}

void TargetBatch::transient(const Image& target, const rg::Lifetime& lifetime, size_t start) {
    auto request = std::ranges::find(requests, &target, &Request::target);
    if (request == requests.end() || request->first != rg::unused || lifetime.imported)
        throw std::logic_error("Invalid storage binding for " + lifetime.name);
    request->first = start + lifetime.first;
    request->last = start + lifetime.last;
}

void TargetBatch::separate(const Request& request) {
    const auto& info = request.image;
    gpu.image(*request.target, {info.extent.width, info.extent.height}, info.format,
              info.usage, info.samples, info.mipLevels, info.extent.depth);
}

void TargetBatch::allocate(std::vector<VmaAllocation>& blocks) {
    std::vector<Request*> shared;
    std::vector<rg::ImageInterval> intervals;
    for (auto& request : requests) {
        if (request.first == rg::unused) {
            separate(request);
            continue;
        }
        // Query the exact creation parameters *including* the alias bit.
        // Querying before creation avoids speculative full-size allocations.
        request.image.flags |= VK_IMAGE_CREATE_ALIAS_BIT;
        VkDeviceImageMemoryRequirements query{VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS};
        query.pCreateInfo = &request.image;
        VkMemoryDedicatedRequirements dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 result{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dedicated};
        vkGetDeviceImageMemoryRequirements(gpu.handle, &query, &result);
        if (dedicated.requiresDedicatedAllocation) {
            separate(request);
            continue;
        }
        const auto& requirements = result.memoryRequirements;
        shared.push_back(&request);
        intervals.push_back({request.first, request.last, requirements.size,
                             requirements.alignment, requirements.memoryTypeBits});
    }

    auto plan = rg::placeImages(intervals);
    blocks.reserve(blocks.size() + plan.size());
    for (const auto& block : plan) {
        if (block.placements.size() == 1) {
            separate(*shared[block.placements.front().image]);
            continue;
        }
        VkMemoryRequirements requirements{block.bytes, block.alignment, block.memoryTypes};
        VmaAllocationCreateInfo options{};
        options.flags = VMA_ALLOCATION_CREATE_CAN_ALIAS_BIT;
        options.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VmaAllocation allocation{};
        gpu.checkAllocation(requirements.size,"Allocate transient image block");
        const auto status = vmaAllocateMemory(gpu.allocator, &requirements, &options, &allocation, nullptr);
        if (status != VK_SUCCESS) {
            // A restricted intersection of memory types can fail even
            // when the individual images fit different heaps.
            if (status != VK_ERROR_OUT_OF_DEVICE_MEMORY && status != VK_ERROR_FEATURE_NOT_PRESENT)
                check(status, "Allocate transient image block");
            for (const auto& part : block.placements) separate(*shared[part.image]);
            continue;
        }
        blocks.push_back(allocation);
        for (const auto& part : block.placements) {
            const auto& request = *shared[part.image];
            auto& target = *request.target;
            target.allocation = allocation;
            target.sharedBytes = intervals[part.image].bytes;
            target.offset = part.offset;
            check(vmaCreateAliasingImage2(gpu.allocator, allocation, part.offset, &request.image, &target.handle),
                  "Bind transient image");
            target.view = gpu.defaultView(target.handle, request.image);
        }
    }
}

} // namespace cosmic::vk
