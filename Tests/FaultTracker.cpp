#include <Renderer/Vulkan/FaultTracker.hpp>
#include <Renderer/Renderer.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using cosmic::vk::FaultTracker;
using cosmic::vk::DiagnosticDispatch;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

unsigned reads{}, queries{};
const void* first{};
const void* last{};
bool bounded{}, wellFormed{};

VKAPI_ATTR void VKAPI_CALL mark(VkCommandBuffer, const void* id) {
    if (!first) first = id;
    last = id;
}

VKAPI_ATTR void VKAPI_CALL checkpoints(VkQueue, uint32_t* count, VkCheckpointDataNV* data) {
    ++reads;
    if (*count < 3 || !data) { *count = 0; return; }
    *count = 3;
    for (unsigned i = 0; i < 3; ++i) {
        wellFormed &= data[i].sType == VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV && !data[i].pNext;
        data[i].stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    }
    data[0].pCheckpointMarker = const_cast<void*>(last);
    data[1].pCheckpointMarker = const_cast<void*>(first);
    data[2].pCheckpointMarker = nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL details(VkDevice, VkDeviceFaultCountsEXT* counts, VkDeviceFaultInfoEXT* info) {
    ++queries;
    wellFormed &= counts->sType == VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT && !counts->pNext;
    if (!info) {
        counts->addressInfoCount = UINT32_MAX;
        counts->vendorInfoCount = UINT32_MAX;
        counts->vendorBinarySize = UINT64_MAX;
        return VK_SUCCESS;
    }
    wellFormed &= info->sType == VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT && !info->pNext;
    bounded = counts->addressInfoCount > 0 && counts->addressInfoCount <= 16 &&
              counts->vendorInfoCount > 0 && counts->vendorInfoCount <= 8 &&
              counts->vendorBinarySize == 0 && !info->pVendorBinaryData;
    std::memcpy(info->description,"Memory\naccess",13);
    counts->addressInfoCount = counts->vendorInfoCount = 1;
    info->pAddressInfos[0].reportedAddress = 0xDEADBEEF;
    std::ranges::fill(info->pVendorInfos[0].description,'v'); // No trailing NUL.
    info->pVendorInfos[0].vendorFaultCode = 341;
    return VK_INCOMPLETE;
}

VKAPI_ATTR VkResult VKAPI_CALL broken(VkDevice, VkDeviceFaultCountsEXT*, VkDeviceFaultInfoEXT*) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

#ifdef VK_KHR_device_fault
VKAPI_ATTR VkResult VKAPI_CALL reports(VkDevice, uint64_t timeout, uint32_t* count, VkDeviceFaultInfoKHR* out) {
    ++queries;
    wellFormed &= timeout == 0 && out && *count > 0 && *count <= 16;
    if (!out || !*count) return VK_TIMEOUT;
    wellFormed &= out[0].sType == VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_KHR && !out[0].pNext;
    *count = 1;
    std::memcpy(out[0].description,"Page fault",10);
    out[0].vendorInfo.vendorFaultCode = 903;
    return VK_SUCCESS;
}
#endif

std::string lose(FaultTracker& tracker) {
    try {
        tracker.check(VK_ERROR_DEVICE_LOST,"Test wait");
    } catch (const cosmic::DeviceLost& error) {
        return error.what();
    }
    throw std::runtime_error("Missed device loss");
}

} // namespace

void checkFaults() {
    wellFormed = true;
    FaultTracker tracker;
    tracker.adapter = "Test adapter";
    tracker.driver = "Test driver";
    DiagnosticDispatch functions;
    functions.info = details;
    functions.mark = mark;
    functions.read = checkpoints;
    tracker.init({}, {}, functions);
    require(tracker.checkpoints() && std::string_view(tracker.reports()) == "VK_EXT_device_fault",
            "Incorrect diagnostics availability");
    tracker.begin(17,9,false,cosmic::RayMode::Hardware);
    tracker.mark({},"cosmic.expired");
    for (int i = 0; i < 5000; ++i) tracker.mark({},"cosmic.capture");
    tracker.mark({},std::string("cosmic.gather"));
    tracker.submitted();
    tracker.begin(18,0,true,cosmic::RayMode::Software);
    tracker.check(VK_SUCCESS,"Normal wait");
    require(tracker.observe(VK_NOT_READY,"Poll") == VK_NOT_READY &&
            tracker.observe(VK_ERROR_OUT_OF_DATE_KHR,"Present") == VK_ERROR_OUT_OF_DATE_KHR &&
            tracker.observe(VK_ERROR_SURFACE_LOST_KHR,"Acquire") == VK_ERROR_SURFACE_LOST_KHR &&
            !tracker.lost() && reads == 0 && queries == 0,"Healthy device queried for fault data");
    const auto text = lose(tracker);
    for (const auto& fragment : {"Test wait", "VK_ERROR_DEVICE_LOST", "Test adapter", "Test driver",
                                 "Last submitted 17, current 18, camera 0, reference, software rays",
                                 "Last submitted camera 9, raster, Vulkan ray queries",
                                 "cosmic.gather at submission 17, camera 9", "no retained marker",
                                 "Memory access", "partial", "341"})
        require(text.contains(fragment),"Incomplete diagnostics");
    require(!text.contains("cosmic.expired") && !text.contains("cosmic.capture") &&
            !text.contains("deadbeef") && !text.contains("3735928559") && text.size() < 1500 &&
            tracker.lost() && reads == 1 && queries == 2 && bounded && wellFormed,
            "Stale marker, unbounded query, or raw address in device diagnostics");
    require(lose(tracker).contains("Recreate") && reads == 1 && queries == 2,
            "Lost device queried repeatedly");

    FaultTracker missing;
    functions.info = nullptr;
    functions.read = nullptr;
    missing.init({}, {}, functions);
    missing.begin(1,0,false,cosmic::RayMode::Off);
    missing.mark({},"ignored");
    const auto raster = lose(missing);
    require(!missing.checkpoints() && !missing.markerCount() && raster.contains("Test wait") &&
            raster.contains("raster, rays off") && !raster.contains("Last submitted camera") &&
            reads == 1 && queries == 2,"Missing extension fallback failed");

    FaultTracker partial;
    functions.info = broken;
    partial.init({}, {}, functions);
    require(lose(partial).contains("count query failed"),"Fault query error hid device loss");
#ifdef VK_KHR_device_fault
    FaultTracker khr;
    functions.info = nullptr;
    functions.reports = reports;
    khr.init({}, {}, functions);
    const auto detail = lose(khr);
    require(wellFormed && queries == 3 && detail.contains("Page fault") && detail.contains("903"),
            "Missing KHR fault record");
#endif
}
