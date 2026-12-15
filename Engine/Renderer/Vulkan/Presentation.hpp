#pragma once

#include <vulkan/vulkan.h>

namespace cosmic::vk {

// Both acquire and present accept a suboptimal image. A failed operation
// must not publish the window's pick or capture. A lost surface requires
// a new native connection before querying capabilities again.
struct Presentation {
    bool invalid = true;
    bool reconnect{};
    bool resizePending{};

    void rebuildSurface() { reconnect = invalid = true; }
    bool pending() const { return invalid || resizePending; }

    bool accept(VkResult result, const char* operation);
    static VkCompositeAlphaFlagBitsKHR compositeAlpha(VkCompositeAlphaFlagsKHR supported);
};

} // namespace cosmic::vk
