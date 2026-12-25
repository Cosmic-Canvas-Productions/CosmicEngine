#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cosmic { enum class RayMode; }

namespace cosmic::vk {

// Device creation owns this chain only until vkCreateDevice returns.
// Do not request vendor dumps, masked faults or any forced device loss.
struct DiagnosticFeatures {
#ifdef VK_KHR_device_fault
    VkPhysicalDeviceFaultFeaturesKHR khr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_KHR};
#endif
    VkPhysicalDeviceFaultFeaturesEXT ext{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    bool checkpoints{};
    void enable(VkPhysicalDevice gpu, std::span<const VkExtensionProperties> available,
                std::vector<const char*>& names, void*& chain);
};

// The device and its single graphics queue own all diagnostic state.
// Tests can supply a dispatch without ever losing a real device.
struct DiagnosticDispatch {
#ifdef VK_KHR_device_fault
    PFN_vkGetDeviceFaultReportsKHR reports{};
#endif
    PFN_vkGetDeviceFaultInfoEXT info{};
    PFN_vkCmdSetCheckpointNV mark{};
    PFN_vkGetQueueCheckpointDataNV read{};
};

class FaultTracker {
public:
    void identify(VkPhysicalDevice gpu);
    void init(VkDevice device, VkQueue queue, DiagnosticDispatch functions);
    void load(VkDevice device, VkQueue queue, const DiagnosticFeatures& enabled);

    void begin(uint64_t serial, uint64_t viewport, bool reference, RayMode backend);
    void submitted() { lastSubmitted = recording; }
    void mark(VkCommandBuffer cmd, std::string_view pass);
    void requireActive() const;
    // Preserve all other statuses for the swapchain and fence policies.
    VkResult observe(VkResult result, const char* operation);
    void check(VkResult result, const char* operation);
    bool lost() const { return failed; }
    const char* reports() const;
    bool checkpoints() const { return !markers.empty(); }
    uint64_t markerCount() const { return issued; }

    std::string adapter, driver;
    uint32_t vendorId{}, deviceId{}, driverVersion{};

private:
    struct Frame {
        uint64_t serial{}, camera{};
        bool reference{};
        RayMode backend{};
    };
    struct Marker {
        uintptr_t tag{};
        uint64_t submission{}, camera{};
        std::array<char,64> name{};
    };
    VkDevice gpu{};
    VkQueue queue{};
    DiagnosticDispatch dispatch;
    std::vector<Marker> markers;
    uint64_t issued{};
    Frame recording{}, lastSubmitted{};
    bool failed{};
    std::string report(const char* operation) const;
};

} // namespace cosmic::vk
