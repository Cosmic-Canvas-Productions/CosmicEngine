#pragma once

#include <Renderer/Renderer.hpp>
#include <vulkan/vulkan.h>

#include <span>
#include <vector>

// The renderer still builds against the Vulkan 1.3 SDK. Revision 3
// of the extension uses present_id2 and the current feedback format.
#if defined(VK_EXT_present_timing) && VK_EXT_PRESENT_TIMING_SPEC_VERSION >= 3 && \
    defined(VK_KHR_present_id2) && defined(VK_KHR_calibrated_timestamps) && !defined(COSMIC_DISABLE_PRESENT_TIMING)
#define COSMIC_PRESENT_TIMING 1
#endif

namespace cosmic::vk {
class Device;

struct PresentFeatures {
    bool instance(std::vector<const char*>& names);
    bool enable(VkPhysicalDevice gpu, std::span<const VkExtensionProperties> extensions,
                std::vector<const char*>& names, void*& chain);
#ifdef COSMIC_PRESENT_TIMING
    VkPhysicalDevicePresentId2FeaturesKHR ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
    VkPhysicalDevicePresentTimingFeaturesEXT timing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
#endif
};

struct PresentCommands {
    void load(VkInstance instance, VkDevice device);
#ifdef COSMIC_PRESENT_TIMING
    PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR capabilities{};
    PFN_vkSetSwapchainPresentTimingQueueSizeEXT queueSize{};
    PFN_vkGetSwapchainTimeDomainPropertiesEXT domains{};
    PFN_vkGetSwapchainTimingPropertiesEXT properties{};
    PFN_vkGetPastPresentationTimingEXT past{};
#endif
};

// State follows the swapchain through a library exchange. A change of
// surface starts a new epoch, including when both extents are the same.
struct PresentationClock {
    void configure(Device& device, VkSwapchainCreateInfoKHR& info);
    void begin(Device& device, VkSwapchainKHR swapchain);
    VkResult present(Device& device, const VkPresentInfoKHR& info, uint64_t serial, bool& recorded);
    uint32_t read(Device& device, VkSwapchainKHR swapchain, uint64_t revision, std::span<PresentTiming> output);
    PresentationInfo status{};
#ifdef COSMIC_PRESENT_TIMING
    static constexpr uint32_t capacity = 64;
    VkPresentStageFlagsEXT stages{};
    uint64_t domain{};
    uint64_t domainRevision{}, propertiesRevision{};
    bool chooseDomain(Device& device, VkSwapchainKHR swapchain);
    bool refresh(Device& device, VkSwapchainKHR swapchain);
#endif
};

} // namespace cosmic::vk
