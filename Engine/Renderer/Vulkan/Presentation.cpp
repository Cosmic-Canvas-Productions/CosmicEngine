#include "Presentation.hpp"
#include "Device.hpp"

#include <stdexcept>

namespace cosmic::vk {

bool Presentation::accept(VkResult result, const char* operation) {
    switch (result) {
    case VK_SUCCESS:
        return true;
    case VK_SUBOPTIMAL_KHR:
        invalid = true;
        return true;
    case VK_ERROR_OUT_OF_DATE_KHR:
        invalid = true;
        return false;
    case VK_ERROR_SURFACE_LOST_KHR:
        rebuildSurface();
        return false;
    default:
        check(result,operation);
        return false;
    }
}

VkCompositeAlphaFlagBitsKHR Presentation::compositeAlpha(VkCompositeAlphaFlagsKHR supported) {
    for (auto mode : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                      VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
        if (supported & mode) return mode;
    throw std::runtime_error("No supported composite alpha mode for this window");
}
} // namespace cosmic::vk
