#include "PresentationClock.hpp"
#include "Device.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace cosmic::vk {
#ifdef COSMIC_PRESENT_TIMING
namespace {
bool supports(std::span<const VkExtensionProperties> extensions, const char* name, uint32_t version = 1) {
    return std::ranges::any_of(extensions,[=](const auto& e) {
        return !std::strcmp(e.extensionName,name) && e.specVersion >= version;
    });
}

// A surface may cease to support timing while the application changes
// monitors. Diagnostics can turn off without disabling presentation.
// Device loss must still use the renderer's normal recovery boundary.
bool usable(Device& device, VkResult result, const char* operation) {
    if (result == VK_ERROR_DEVICE_LOST) device.faults.check(result,operation);
    return result == VK_SUCCESS;
}
} // namespace

bool PresentFeatures::instance(std::vector<const char*>& names) {
    const auto name = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
    if (std::ranges::any_of(names,[=](auto value) { return !std::strcmp(value,name); })) return true;
    const auto available = enumerate<VkExtensionProperties>([](uint32_t* n, VkExtensionProperties* out) {
        return vkEnumerateInstanceExtensionProperties(nullptr,n,out);
    });
    if (!supports(available,name)) return false;
    names.push_back(name);
    return true;
}

bool PresentFeatures::enable(VkPhysicalDevice gpu, std::span<const VkExtensionProperties> available,
                             std::vector<const char*>& names, void*& chain) {
    if (!supports(available,VK_KHR_PRESENT_ID_2_EXTENSION_NAME) ||
        !supports(available,VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ||
        !supports(available,VK_EXT_PRESENT_TIMING_EXTENSION_NAME,3)) return false;
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&ids};
    ids.pNext = &timing;
    vkGetPhysicalDeviceFeatures2(gpu,&features);
    if (!ids.presentId2 || !timing.presentTiming) return false;
    // Observe the existing present mode without scheduling a target.
    timing.presentAtRelativeTime = timing.presentAtAbsoluteTime = VK_FALSE;
    timing.pNext = chain;
    chain = &ids;
    names.insert(names.end(),{VK_KHR_PRESENT_ID_2_EXTENSION_NAME,VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
                              VK_EXT_PRESENT_TIMING_EXTENSION_NAME});
    return true;
}

void PresentCommands::load(VkInstance instance, VkDevice device) {
    capabilities = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR>(
        vkGetInstanceProcAddr(instance,"vkGetPhysicalDeviceSurfaceCapabilities2KHR"));
    queueSize = reinterpret_cast<PFN_vkSetSwapchainPresentTimingQueueSizeEXT>(
        vkGetDeviceProcAddr(device,"vkSetSwapchainPresentTimingQueueSizeEXT"));
    domains = reinterpret_cast<PFN_vkGetSwapchainTimeDomainPropertiesEXT>(
        vkGetDeviceProcAddr(device,"vkGetSwapchainTimeDomainPropertiesEXT"));
    properties = reinterpret_cast<PFN_vkGetSwapchainTimingPropertiesEXT>(
        vkGetDeviceProcAddr(device,"vkGetSwapchainTimingPropertiesEXT"));
    past = reinterpret_cast<PFN_vkGetPastPresentationTimingEXT>(
        vkGetDeviceProcAddr(device,"vkGetPastPresentationTimingEXT"));
}

void PresentationClock::configure(Device& device, VkSwapchainCreateInfoKHR& info) {
    *this = {};
    const auto& api = device.presentCommands;
    if (!api.capabilities || !api.queueSize || !api.domains || !api.properties || !api.past) return;
    VkPhysicalDeviceSurfaceInfo2KHR surface{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,nullptr,info.surface};
    VkPresentTimingSurfaceCapabilitiesEXT timing{VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT};
    VkSurfaceCapabilitiesPresentId2KHR ids{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR,&timing};
    VkSurfaceCapabilities2KHR caps{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR,&ids};
    check(api.capabilities(device.gpu,&surface,&caps),"Query presentation timing stages");
    if (!ids.presentId2Supported || !timing.presentTimingSupported) return;
    stages = timing.presentStageQueries & (VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT |
        VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT | VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT |
        VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_VISIBLE_BIT_EXT);
    if (stages) info.flags |= VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR | VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT;
}

bool PresentationClock::chooseDomain(Device& device, VkSwapchainKHR swapchain) {
    // All implementations of this extension expose a stage-local clock.
    // Prefer a swapchain-local domain when available. Both report ns.
    std::array<VkTimeDomainKHR,32> clocks{};
    std::array<uint64_t,32> ids{};
    VkSwapchainTimeDomainPropertiesEXT info{VK_STRUCTURE_TYPE_SWAPCHAIN_TIME_DOMAIN_PROPERTIES_EXT};
    info.timeDomainCount = uint32_t(clocks.size());
    info.pTimeDomains = clocks.data();
    info.pTimeDomainIds = ids.data();
    if (!usable(device,device.presentCommands.domains(device.handle,swapchain,&info,&domainRevision),
                "Query presentation clock domains")) return false;
    for (auto clock : {VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT,VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT}) {
        for (uint32_t i = 0; i < info.timeDomainCount; ++i) {
            if (clocks[i] != clock) continue;
            domain = ids[i];
            return true;
        }
    }
    return false;
}

bool PresentationClock::refresh(Device& device, VkSwapchainKHR swapchain) {
    VkSwapchainTimingPropertiesEXT info{VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT};
    if (!usable(device,device.presentCommands.properties(device.handle,swapchain,&info,&propertiesRevision),
                "Query presentation period")) return false;
    status.refreshDurationNs = info.refreshDuration;
    status.refreshIntervalNs = info.refreshInterval;
    return true;
}

void PresentationClock::begin(Device& device, VkSwapchainKHR swapchain) {
    if (!stages || !chooseDomain(device,swapchain) || !refresh(device,swapchain)) return;
    if (!usable(device,device.presentCommands.queueSize(device.handle,swapchain,capacity),
                "Reserve presentation timing records")) return;
    status.queueEnd = (stages & VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT) != 0;
    status.dequeued = (stages & VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT) != 0;
    status.firstPixelOut = (stages & VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT) != 0;
    status.firstPixelVisible = (stages & VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_VISIBLE_BIT_EXT) != 0;
    status.active = true;
}

VkResult PresentationClock::present(Device& device, const VkPresentInfoKHR& info, uint64_t serial, bool& recorded) {
    // An application is free to stop polling. Never wait for a report or
    // submit another query into a full feedback queue in that case.
    recorded = false;
    // A zero serial explicitly skips this sample while preserving
    // outstanding measurements from earlier submissions.
    if (!serial || !status.active || status.pending >= capacity) return vkQueuePresentKHR(device.queue,&info);
    VkPresentTimingInfoEXT stage{VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT};
    stage.timeDomainId = domain;
    stage.presentStageQueries = stages;
    VkPresentTimingsInfoEXT request{VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT,info.pNext,1,&stage};
    VkPresentId2KHR id{VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR,&request,1,&serial};
    auto present = info;
    present.pNext = &id;
    const auto result = vkQueuePresentKHR(device.queue,&present);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        ++status.pending;
        recorded = true;
    }
    return result;
}

uint32_t PresentationClock::read(Device& device, VkSwapchainKHR swapchain, uint64_t revision,
                                 std::span<PresentTiming> output) {
    if (!swapchain || !status.active || !status.pending || output.empty()) return 0;
    std::array<VkPastPresentationTimingEXT,16> timings{};
    std::array<std::array<VkPresentStageTimeEXT,4>,16> values{};
    VkPastPresentationTimingInfoEXT info{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT};
    info.swapchain = swapchain;
    VkPastPresentationTimingPropertiesEXT props{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT};
    props.presentationTimingCount = uint32_t(std::min<size_t>({timings.size(),output.size(),status.pending}));
    props.pPresentationTimings = timings.data();
    for (uint32_t i = 0; i < props.presentationTimingCount; ++i) {
        timings[i].sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT;
        timings[i].presentStageCount = uint32_t(values[i].size());
        timings[i].pPresentStages = values[i].data();
    }
    const auto result = device.presentCommands.past(device.handle,&info,&props);
    if (result != VK_INCOMPLETE && !usable(device,result,"Read presentation timing")) {
        status = {};
        return 0;
    }

    // Only complete reports free an entry. Use stage flags instead of
    // assuming the driver returns the timestamps in a particular order.
    uint32_t written = 0;
    for (uint32_t i = 0; i < props.presentationTimingCount; ++i) {
        const auto& r = timings[i];
        if (!r.reportComplete) continue;
        --status.pending;
        auto& sample = output[written++];
        sample = {r.presentId,revision,r.timeDomainId};
        if (r.timeDomain != VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT &&
            r.timeDomain != VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT) continue;
        for (uint32_t j = 0; j < r.presentStageCount; ++j) {
            const auto v = values[i][j];
            switch (v.stage) {
            case VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT: sample.queueEndNs = v.time; break;
            case VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT: sample.dequeuedNs = v.time; break;
            case VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT: sample.firstPixelOutNs = v.time; break;
            case VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_VISIBLE_BIT_EXT: sample.firstPixelVisibleNs = v.time; break;
            }
        }
    }
    if ((props.timeDomainsCounter != domainRevision && !chooseDomain(device,swapchain)) ||
        (props.timingPropertiesCounter != propertiesRevision && !refresh(device,swapchain))) status = {};
    return written;
}
#else
bool PresentFeatures::instance(std::vector<const char*>&) { return false; }
bool PresentFeatures::enable(VkPhysicalDevice,std::span<const VkExtensionProperties>,std::vector<const char*>&,void*&) {
    return false;
}
void PresentCommands::load(VkInstance,VkDevice) {}
void PresentationClock::configure(Device&,VkSwapchainCreateInfoKHR&) {}
void PresentationClock::begin(Device&,VkSwapchainKHR) {}
VkResult PresentationClock::present(Device& device,const VkPresentInfoKHR& info,uint64_t,bool& recorded) {
    recorded = false;
    return vkQueuePresentKHR(device.queue,&info);
}
uint32_t PresentationClock::read(Device&,VkSwapchainKHR,uint64_t,std::span<PresentTiming>) { return 0; }
#endif
} // namespace cosmic::vk
