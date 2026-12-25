#include "FaultTracker.hpp"
#include <Core/FailureJournal.hpp>
#include "Device.hpp"

#include <algorithm>
#include <cstring>
#include <sstream>
#include <type_traits>

namespace cosmic::vk {
namespace {

template<size_t N>
std::string clean(const char (&value)[N]) {
    std::string text(value,std::find(value,value+N,'\0'));
    for (auto& c : text)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return text;
}

void readExt(std::ostream& out, VkDevice gpu, PFN_vkGetDeviceFaultInfoEXT get) {
    VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    auto result = get(gpu,&counts,nullptr);
    if (result != VK_SUCCESS) {
        out << "\n  Fault count query failed (" << result << ')';
        return;
    }
    // Bound storage even if the driver advertises unexpectedly large counts.
    std::array<VkDeviceFaultAddressInfoEXT,16> addresses{};
    std::array<VkDeviceFaultVendorInfoEXT,8> vendors{};
    counts.addressInfoCount = std::min(counts.addressInfoCount,uint32_t(addresses.size()));
    counts.vendorInfoCount = std::min(counts.vendorInfoCount,uint32_t(vendors.size()));
    counts.vendorBinarySize = 0;
    VkDeviceFaultInfoEXT fault{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    fault.pAddressInfos = counts.addressInfoCount ? addresses.data() : nullptr;
    fault.pVendorInfos = counts.vendorInfoCount ? vendors.data() : nullptr;
    result = get(gpu,&counts,&fault);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        out << "\n  Fault detail query failed (" << result << ')';
        return;
    }
    out << "\n  EXT fault " << clean(fault.description);
    if (result == VK_INCOMPLETE) out << " (partial)";
    for (uint32_t i = 0; i < std::min(counts.addressInfoCount,uint32_t(addresses.size())); ++i)
        out << "\n    Address type " << addresses[i].addressType;
    for (uint32_t i = 0; i < std::min(counts.vendorInfoCount,uint32_t(vendors.size())); ++i)
        out << "\n    Vendor code " << vendors[i].vendorFaultCode << ' ' << clean(vendors[i].description);
}

#ifdef VK_KHR_device_fault
void readKhr(std::ostream& out, VkDevice gpu, PFN_vkGetDeviceFaultReportsKHR get) {
    std::array<VkDeviceFaultInfoKHR,16> faults{};
    for (auto& f : faults) f.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_KHR;
    uint32_t count = uint32_t(faults.size());
    const auto result = get(gpu,0,&count,faults.data());
    if (result == VK_TIMEOUT) { out << "\n  No fault records available"; return; }
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        out << "\n  Fault report query failed (" << result << ')';
        return;
    }
    for (uint32_t i = 0; i < std::min(count,uint32_t(faults.size())); ++i) {
        const auto& f = faults[i];
        out << "\n  KHR fault " << clean(f.description) << " [flags " << f.flags
            << ", address type " << f.faultAddressInfo.addressType << ", vendor code "
            << f.vendorInfo.vendorFaultCode << "] " << clean(f.vendorInfo.description);
    }
    if (result == VK_INCOMPLETE) out << "\n  Additional fault records omitted";
}
#endif

} // namespace

void DiagnosticFeatures::enable(VkPhysicalDevice gpu, std::span<const VkExtensionProperties> available,
                                std::vector<const char*>& names, void*& chain) {
    auto has = [&](const char* name) {
        return std::ranges::any_of(available,[&](const auto& ext) { return !std::strcmp(ext.extensionName,name); });
    };
    checkpoints = has(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    if (checkpoints) names.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    auto supports = [&](auto feature) {
        VkPhysicalDeviceFeatures2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&feature};
        vkGetPhysicalDeviceFeatures2(gpu,&all);
        return feature.deviceFault == VK_TRUE;
    };
#ifdef VK_KHR_device_fault
    if (has(VK_KHR_DEVICE_FAULT_EXTENSION_NAME) && supports(khr)) {
        names.push_back(VK_KHR_DEVICE_FAULT_EXTENSION_NAME);
        khr.deviceFault = VK_TRUE;
        khr.pNext = chain;
        chain = &khr;
        return;
    }
#endif
    if (has(VK_EXT_DEVICE_FAULT_EXTENSION_NAME) && supports(ext)) {
        names.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
        ext.deviceFault = VK_TRUE;
        ext.pNext = chain;
        chain = &ext;
    }
}

void FaultTracker::identify(VkPhysicalDevice physical) {
    VkPhysicalDeviceDriverProperties details{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&details};
    vkGetPhysicalDeviceProperties2(physical,&props);
    adapter = clean(props.properties.deviceName);
    driver = clean(details.driverName) + " " + clean(details.driverInfo);
    vendorId = props.properties.vendorID;
    deviceId = props.properties.deviceID;
    driverVersion = props.properties.driverVersion;
    failure::signal(failure::Phase::Adapter,(uint64_t(vendorId)<<32) | deviceId);
    failure::signal(failure::Phase::Driver,driverVersion);
}

void FaultTracker::load(VkDevice device, VkQueue graphics, const DiagnosticFeatures& enabled) {
    DiagnosticDispatch functions;
    auto resolve = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(vkGetDeviceProcAddr(device,name));
    };
#ifdef VK_KHR_device_fault
    if (enabled.khr.deviceFault) resolve(functions.reports,"vkGetDeviceFaultReportsKHR");
#endif
    if (enabled.ext.deviceFault) resolve(functions.info,"vkGetDeviceFaultInfoEXT");
    if (enabled.checkpoints) {
        resolve(functions.mark,"vkCmdSetCheckpointNV");
        resolve(functions.read,"vkGetQueueCheckpointDataNV");
    }
    init(device,graphics,functions);
}

void FaultTracker::init(VkDevice device, VkQueue graphics, DiagnosticDispatch functions) {
    gpu = device;
    queue = graphics;
    dispatch = functions;
    if (dispatch.mark && dispatch.read) markers.resize(4096);
}

const char* FaultTracker::reports() const {
#ifdef VK_KHR_device_fault
    if (dispatch.reports) return "VK_KHR_device_fault";
#endif
    return dispatch.info ? "VK_EXT_device_fault" : "off";
}

void FaultTracker::begin(uint64_t serial, uint64_t viewport, bool reference, RayMode backend) {
    recording = {serial,viewport,reference,backend};
}

void FaultTracker::mark(VkCommandBuffer cmd, std::string_view pass) {
    if (markers.empty()) return;
    // The marker is an opaque number. Never keep a pointer into the graph
    // or dereference a value returned by the driver. Detect expired entries.
    uintptr_t tag = static_cast<uintptr_t>(++issued);
    if (!tag) tag = static_cast<uintptr_t>(++issued);
    auto& entry = markers[tag % markers.size()];
    entry.tag = tag;
    entry.submission = recording.serial;
    entry.camera = recording.camera;
    const auto n = std::min(pass.size(),entry.name.size()-1);
    std::copy_n(pass.begin(),n,entry.name.begin());
    entry.name[n] = '\0';
    dispatch.mark(cmd,reinterpret_cast<const void*>(tag));
}

void FaultTracker::requireActive() const {
    if (failed) throw DeviceLost("The Vulkan device was lost. Recreate the renderer.");
}

VkResult FaultTracker::observe(VkResult result, const char* operation) {
    if (result != VK_ERROR_DEVICE_LOST) return result;
    requireActive();
    failed = true;
    failure::signal(failure::Phase::DeviceLost,recording.serial,lastSubmitted.serial);
    throw DeviceLost(report(operation));
}

void FaultTracker::check(VkResult result, const char* operation) {
    vk::check(observe(result,operation),operation);
}

std::string FaultTracker::report(const char* operation) const {
    std::ostringstream out;
    // A raster camera can use hardware or software rays for lighting.
    // At a fence wait the recording camera may differ from the last
    // submission. Keep both paths without inferring which one failed.
    auto describe = [&](const Frame& frame) {
        out << "camera " << frame.camera << (frame.reference ? ", reference" : ", raster");
        if (frame.backend == RayMode::Hardware) out << ", Vulkan ray queries";
        else if (frame.backend == RayMode::Software) out << ", software rays";
        else if (frame.backend == RayMode::Off) out << ", rays off";
    };
    out << operation << " failed: VK_ERROR_DEVICE_LOST\n  " << adapter << " [" << std::hex
        << vendorId << '/' << deviceId << std::dec << "] " << driver << " (" << driverVersion << ')'
        << "\n  Last submitted " << lastSubmitted.serial << ", current " << recording.serial << ", ";
    describe(recording);
    if (lastSubmitted.serial) {
        out << "\n  Last submitted ";
        describe(lastSubmitted);
    }
    if (!markers.empty()) {
        std::array<VkCheckpointDataNV,32> data{};
        for (auto& point : data) point.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
        uint32_t count = uint32_t(data.size());
        dispatch.read(queue,&count,data.data());
        for (uint32_t i = 0; i < std::min(count,uint32_t(data.size())); ++i) {
            const auto tag = reinterpret_cast<uintptr_t>(data[i].pCheckpointMarker);
            const auto& entry = markers[tag % markers.size()];
            out << "\n  Queue stage 0x" << std::hex << data[i].stage << std::dec;
            if (tag && entry.tag == tag)
                out << " reached " << entry.name.data() << " at submission " << entry.submission
                    << ", camera " << entry.camera;
            else out << " has no retained marker";
        }
    }
#ifdef VK_KHR_device_fault
    if (dispatch.reports) readKhr(out,gpu,dispatch.reports);
#endif
    if (dispatch.info) readExt(out,gpu,dispatch.info);
    return out.str();
}

} // namespace cosmic::vk
