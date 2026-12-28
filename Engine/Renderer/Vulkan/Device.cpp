#include "Device.hpp"
#include "Deferred.hpp"
#include "Selection.hpp"
#include "HeapStats.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace cosmic {
AllocationLimitExceeded::AllocationLimitExceeded(const char* operation, uint64_t used, uint64_t bytes, uint64_t maximum)
    : std::runtime_error(std::string(operation) + " would exceed the renderer allocation limit (" +
          std::to_string(used) + " active + " + std::to_string(bytes) + " requested > " +
          std::to_string(maximum) + " bytes)"), active(used), requested(bytes), limit(maximum) {}
}

namespace cosmic::vk {

void check(VkResult result, const char* operation) {
    if (result == VK_SUCCESS) return;
    const auto message = std::string(operation) + " failed: " + string_VkResult(result);
    if (result == VK_ERROR_DEVICE_LOST) throw DeviceLost(message);
    if (result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
        throw SurfaceChange(message,result);
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
        throw VulkanMemoryError(message,result == VK_ERROR_OUT_OF_DEVICE_MEMORY);
    throw std::runtime_error(message);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL onDebug(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        ++errors;
    std::cerr << "Vulkan: " << data->pMessage << '\n';
    return VK_FALSE;
}

void RayDevice::load(VkDevice device) {
    auto entry = [&](const char* name) {
        const auto fn = vkGetDeviceProcAddr(device, name);
        if (!fn) throw std::runtime_error(std::string("Missing Vulkan extension command ") + name);
        return fn;
    };
    create = reinterpret_cast<decltype(create)>(entry("vkCreateAccelerationStructureKHR"));
    destroy = reinterpret_cast<decltype(destroy)>(entry("vkDestroyAccelerationStructureKHR"));
    sizes = reinterpret_cast<decltype(sizes)>(entry("vkGetAccelerationStructureBuildSizesKHR"));
    address = reinterpret_cast<decltype(address)>(entry("vkGetAccelerationStructureDeviceAddressKHR"));
    build = reinterpret_cast<decltype(build)>(entry("vkCmdBuildAccelerationStructuresKHR"));
}

static bool supportsRayQuery(VkPhysicalDevice gpu, RayDevice& rays, std::span<const VkExtensionProperties> extensions) {
    for (const char* name : {VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                             VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME}) {
        if (std::ranges::none_of(extensions, [&](const auto& ext) { return !std::strcmp(ext.extensionName, name); }))
            return false;
    }

    VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &acceleration};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12};
    vkGetPhysicalDeviceFeatures2(gpu, &features);
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rays.limits};
    vkGetPhysicalDeviceProperties2(gpu, &properties);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(gpu, VK_FORMAT_R32G32B32_SFLOAT, &format);
    return query.rayQuery && acceleration.accelerationStructure && v12.bufferDeviceAddress &&
        rays.limits.maxPerStageDescriptorAccelerationStructures && rays.limits.maxDescriptorSetAccelerationStructures &&
        (format.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR);
}

VkDeviceAddress Device::address(VkBuffer buffer) const {
    const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
    const auto result = vkGetBufferDeviceAddress(handle, &info);
    if (!result) throw std::runtime_error("Missing GPU buffer address");
    return result;
}

void Device::init(SDL_Window* window, bool allowRays, const Geometry& geometry, const ShaderPair& shaders,
                  const RendererOptions& options) {
    const bool validate = options.validate, diagnostics = options.diagnostics, presentTiming = options.presentTiming;
    std::vector<const char*> extensions;
    if (window) {
        uint32_t count{};
        const auto names = SDL_Vulkan_GetInstanceExtensions(&count);
        if (!names) throw std::runtime_error(SDL_GetError());
        extensions.assign(names,names+count);
    }
    PresentFeatures timing;
    const bool surfaceQueries = window && presentTiming && timing.instance(extensions);
    const char* layer = "VK_LAYER_KHRONOS_validation";
    if (validate)
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    applicationName = options.applicationName;
    if (applicationName.empty() && window)
        if (const char* title = SDL_GetWindowTitle(window)) applicationName = title;
    if (applicationName.empty()) applicationName = "Cosmic Engine";
    if (applicationName.find('\0') != std::string::npos) throw std::invalid_argument("Application name contains NUL");
    app.pApplicationName = applicationName.c_str();
    app.pEngineName = "Cosmic Engine";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = validate ? 1 : 0;
    info.ppEnabledLayerNames = &layer;
    check(vkCreateInstance(&info, nullptr, &instance), "Create Vulkan 1.3 instance");

    if (validate) {
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug.pfnUserCallback = onDebug;
        const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        // Resolve both commands before acquiring the messenger. Teardown
        // can also run after a later step of device creation fails.
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (!create || !destroyMessenger)
            throw std::runtime_error("Missing Vulkan debug messenger commands");
        check(create(instance, &debug, nullptr, &messenger), "Create validation messenger");
    }
    if (window && !SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface))
        throw std::runtime_error(SDL_GetError());
    selectGpu(allowRays,geometry,shaders,options);

    const float priority = 1;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = family;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features.synchronization2 = VK_TRUE;
    features.dynamicRendering = VK_TRUE;
    features.pipelineCreationCacheControl = pipelineCacheControl;
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.drawIndirectCount = indirect.drawCount;
    features.pNext = &v12;
    const auto supported = enumerate<VkExtensionProperties>([&](uint32_t* n, VkExtensionProperties* out) {
        return vkEnumerateDeviceExtensionProperties(gpu, nullptr, n, out);
    });
    const bool hardware = allowRays && indirect.compute && supportsRayQuery(gpu, rays, supported);
    std::vector<const char*> deviceExtensions;
    if (surface) deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (hardware)
        deviceExtensions.insert(deviceExtensions.end(), {VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                                VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME});
    memoryBudget = std::ranges::any_of(supported, [](const auto& ext) {
        return !std::strcmp(ext.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    });
    if (memoryBudget) deviceExtensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
    if (hardware) {
        v12.pNext = &acceleration;
        v12.bufferDeviceAddress = query.rayQuery = acceleration.accelerationStructure = VK_TRUE;
    }
    // Thin transmission uses a different write mask for each RGB draw.
    // A dynamic mask allows all three to share a single Vulkan pipeline.
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT masks{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    if (std::ranges::any_of(supported,[](const auto& ext) {
            return !std::strcmp(ext.extensionName,VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
        })) {
        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT availableMasks{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 availableFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&availableMasks};
        vkGetPhysicalDeviceFeatures2(gpu,&availableFeatures);
        if (availableMasks.extendedDynamicState3ColorWriteMask) {
            masks.extendedDynamicState3ColorWriteMask=VK_TRUE;
            masks.pNext=v12.pNext;
            v12.pNext=&masks;
            deviceExtensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
        }
    }
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executables{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    if (options.pipelineStatistics && std::ranges::any_of(supported,[](const auto& ext) {
            return !std::strcmp(ext.extensionName,VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
        })) {
        VkPhysicalDeviceFeatures2 caps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&executables};
        vkGetPhysicalDeviceFeatures2(gpu,&caps);
        if (executables.pipelineExecutableInfo) {
            executables.pNext=v12.pNext;
            v12.pNext=&executables;
            deviceExtensions.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
        }
    }
    const bool feedback = surfaceQueries && timing.enable(gpu,supported,deviceExtensions,v12.pNext);
    DiagnosticFeatures extensionsForDiagnostics;
    if (diagnostics) extensionsForDiagnostics.enable(gpu,supported,deviceExtensions,v12.pNext);
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.pNext = &features;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = uint32_t(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    VkPhysicalDeviceFeatures available{}, enabled{};
    vkGetPhysicalDeviceFeatures(gpu, &available);
    // Stay inside descriptor backing storage even on malformed
    // shader accesses. Retain the independent CPU range checks.
    enabled.robustBufferAccess = available.robustBufferAccess;
    enabled.samplerAnisotropy = available.samplerAnisotropy;
    enabled.textureCompressionBC = available.textureCompressionBC;
    enabled.dualSrcBlend = available.dualSrcBlend;
    bcTextures = enabled.textureCompressionBC != 0;
    // SPIR-V declares Geometry for fragment PrimitiveId even without a geometry stage.
    enabled.geometryShader = available.geometryShader;
    primitiveId = enabled.geometryShader != 0;
    enabled.multiDrawIndirect = indirect.multiDraw;
    enabled.drawIndirectFirstInstance = indirect.firstInstance;
    anisotropy = enabled.samplerAnisotropy != 0;
    deviceInfo.pEnabledFeatures = &enabled;
    check(vkCreateDevice(gpu, &deviceInfo, nullptr, &handle), "Create logical device");
    if (executables.pipelineExecutableInfo) {
        executableProperties=reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
            vkGetDeviceProcAddr(handle,"vkGetPipelineExecutablePropertiesKHR"));
        executableStatistics=reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
            vkGetDeviceProcAddr(handle,"vkGetPipelineExecutableStatisticsKHR"));
        if (!executableProperties) executableStatistics=nullptr;
    }
    if (options.pipelineStatistics && !executableStatistics)
        std::clog << "Pipeline statistics unavailable on the selected Vulkan device\n";
    if (masks.extendedDynamicState3ColorWriteMask)
        setColorWriteMask=reinterpret_cast<PFN_vkCmdSetColorWriteMaskEXT>(
            vkGetDeviceProcAddr(handle,"vkCmdSetColorWriteMaskEXT"));
    // Dispersion still requires independent masks. Use one transmission
    // pipeline for both cases and keep the original paths on other devices.
    dualSourceBlend=enabled.dualSrcBlend && setColorWriteMask;
    vkGetDeviceQueue(handle, family, 0, &queue);
    faults.load(handle,queue,extensionsForDiagnostics);
    if (feedback) presentCommands.load(instance,handle);
    if (diagnostics)
        std::cout << "Device diagnostics: " << faults.driver << " | " << faults.reports()
                  << " | queue checkpoints " << (faults.checkpoints() ? "on" : "off") << '\n';
    if (validate) {
        beginLabel = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
            vkGetDeviceProcAddr(handle, "vkCmdBeginDebugUtilsLabelEXT"));
        endLabel = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
            vkGetDeviceProcAddr(handle, "vkCmdEndDebugUtilsLabelEXT"));
    }
    VmaAllocatorCreateInfo memory{};
    if (hardware) {
        rays.load(handle);
        memory.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    }
    memory.vulkanApiVersion = app.apiVersion;
    memory.instance = instance;
    memory.physicalDevice = gpu;
    memory.device = handle;
    check(vmaCreateAllocator(&memory, &allocator), "Initialize VMA");
}

MemoryStats Device::memoryStats() const {
    MemoryStats result;
    result.driverBudget = memoryBudget;
    result.allocationLimit = allocationLimit;
    visitHeapStats(*this, [&](const HeapMemory& heap) { result.heaps.push_back(heap); });
    return result;
}

static VkSampleCountFlags imageSamples(VkPhysicalDevice gpu, VkFormat format, VkImageUsageFlags usage) {
    VkImageFormatProperties props{};
    const auto result = vkGetPhysicalDeviceImageFormatProperties(gpu, format, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, usage, 0, &props);
    return result == VK_SUCCESS ? props.sampleCounts : 0;
}

void Device::selectGpu(bool allowRays, const Geometry& geometry, const ShaderPair& shaders,
                       const RendererOptions& options) {
    const auto devices = enumerate<VkPhysicalDevice>([&](uint32_t* n, VkPhysicalDevice* out) {
        return vkEnumeratePhysicalDevices(instance, n, out);
    });
    int bestScore = -1;
    std::string incompatible;
    for (auto candidate : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.apiVersion < VK_API_VERSION_1_3)
            continue;
        VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        v13.pNext = &v12;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &v13;
        vkGetPhysicalDeviceFeatures2(candidate, &features);
        if (!v13.dynamicRendering || !v13.synchronization2)
            continue;
        const auto extensions = enumerate<VkExtensionProperties>([&](uint32_t* n, VkExtensionProperties* out) {
            return vkEnumerateDeviceExtensionProperties(candidate, nullptr, n, out);
        });
        if (surface && !std::ranges::any_of(extensions, [](const auto& ext) {
                return std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            }))
            continue;
        if (!imageSamples(candidate, hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
            continue;

        VkFormat depth = VK_FORMAT_UNDEFINED;
        for (auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
            if (imageSamples(candidate, format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
                depth = format;
                break;
            }
        }
        if (depth == VK_FORMAT_UNDEFINED)
            continue;
        // Use the same path and storage checks that bind the geometry. A
        // ray-query extension on a forward-only device is insufficient.
        RenderPath path;
        try {
            path = choosePath(candidate,depth,features.features.geometryShader != 0,geometry,shaders,options);
        } catch (const std::runtime_error& error) {
            incompatible = error.what();
            continue;
        } catch (const std::invalid_argument& error) {
            incompatible = error.what();
            continue;
        }
        const bool deferred = path != RenderPath::Forward;
        RayDevice query;
        const bool hardware = allowRays && deferred && traceStorage(props.limits,geometry,false) &&
                              supportsRayQuery(candidate,query,extensions);
        const bool software = deferred && (geometry.backgroundOnly || bool(geometry.softwareGeometry)) &&
                              !shaders.software.lighting.empty() && !shaders.software.overlay.empty() &&
                              traceStorage(props.limits,geometry,true);
        uint32_t n{};
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, families.data());
        for (uint32_t i = 0; i < n; ++i) {
            if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (surface) {
                VkBool32 present{};
                check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present), "Query present support");
                if (!present) continue;
            }
            const bool compute = (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
            const int priority = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 :
                                 props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1 : 0;
            const int score = adapterScore(options.rays,priority,compute,deferred,hardware && compute,software && compute);
            if (score < 0) {
                incompatible = options.rays == RayMode::Hardware ?
                    "Hardware tracing requires a deferred scene with Vulkan ray queries" :
                    "Software tracing requires a deferred scene, triangle trees, compute and storage buffers";
                continue;
            }
            if (score > bestScore) {
                bestScore = score;
                gpu = candidate;
                pipelineCacheControl = v13.pipelineCreationCacheControl != 0;
                depthFormat = depth;
                family = i;
                indirect = {compute, features.features.multiDrawIndirect != 0,
                            features.features.drawIndirectFirstInstance != 0, v12.drawIndirectCount != 0,
                            props.limits.maxDrawIndirectCount, props.limits.maxComputeWorkGroupCount[0]};
                timestampBits = families[i].timestampValidBits;
                limits = props.limits;
                maxStorageRange = limits.maxStorageBufferRange;
                timestampPeriod = props.limits.timestampPeriod;
            }
            if (compute) break;
        }
    }
    if (!gpu && !incompatible.empty()) throw std::runtime_error(incompatible);
    if (!gpu)
        throw std::runtime_error(surface ?
            "Need a Vulkan 1.3 graphics/present queue, dynamic rendering, sync2, HDR and depth support" :
            "Need a Vulkan 1.3 graphics queue, dynamic rendering, sync2, HDR and depth support");

    const auto supported = imageSamples(gpu, hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &
                           imageSamples(gpu, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    if (options.multisample && (supported & VK_SAMPLE_COUNT_4_BIT))
        samples = VK_SAMPLE_COUNT_4_BIT;
    faults.identify(gpu);
    std::cout << "Vulkan: " << faults.adapter << '\n';
}

// A resolved solar disk can exceed 500,000 at EV100 11. Only the
// camera path needs this range. Keep geometry, moments, lighting
// reservoirs and participating media at their native precision.
void Device::selectCameraFormat() {
    constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                              VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(gpu, referenceFormat, &properties);
    if ((properties.optimalTilingFeatures & required) != required) return;
    if (!(imageSamples(gpu, referenceFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) & samples)) return;
    constexpr auto resolved = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (imageSamples(gpu, referenceFormat, resolved) & VK_SAMPLE_COUNT_1_BIT) cameraFormat = referenceFormat;
}

// The per-renderer limit concerns active resource bytes, including
// staging buffers. Unused VMA block space and WSI/driver allocations are
// outside it. All allocator requests are made on the render thread.
void Device::checkAllocation(VkDeviceSize bytes, const char* operation) const {
    if (!allocationLimit) return;
    const auto active = activeAllocationBytes(*this);
    if (active > allocationLimit || bytes > allocationLimit-active)
        throw AllocationLimitExceeded(operation,active,bytes,allocationLimit);
}

void Device::checkAllocation(const VkBufferCreateInfo& info, const char* operation) const {
    if (!allocationLimit) return;
    VkDeviceBufferMemoryRequirements query{VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS};
    query.pCreateInfo = &info;
    VkMemoryRequirements2 result{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceBufferMemoryRequirements(handle,&query,&result);
    checkAllocation(result.memoryRequirements.size,operation);
}

void Device::checkAllocation(const VkImageCreateInfo& info, const char* operation) const {
    if (!allocationLimit) return;
    VkDeviceImageMemoryRequirements query{VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS};
    query.pCreateInfo = &info;
    VkMemoryRequirements2 result{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(handle,&query,&result);
    checkAllocation(result.memoryRequirements.size,operation);
}

void Device::buffer(Buffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage, bool readback) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = bytes;
    info.usage = usage;
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | (readback ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT :
                                                               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    VmaAllocationInfo memory{};
    checkAllocation(info,readback ? "Allocate readback buffer" : "Allocate mapped buffer");
    check(vmaCreateBuffer(allocator, &info, &alloc, &out.handle, &out.allocation, &memory), "Allocate buffer");
    out.mapped = memory.pMappedData;
}

void Device::localBuffer(Buffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = bytes;
    info.usage = usage;
    VmaAllocationCreateInfo memory{};
    memory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    memory.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    checkAllocation(info,(usage & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR) ?
                         "Allocate acceleration structure" : "Allocate GPU buffer");
    check(vmaCreateBuffer(allocator, &info, &memory, &out.handle, &out.allocation, nullptr), "Allocate GPU buffer");
}

VkImageCreateInfo imageInfo(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                            VkSampleCountFlagBits sampleCount, uint32_t levels, uint32_t depth) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.extent = {extent.width, extent.height, depth};
    info.mipLevels = levels;
    info.arrayLayers = 1;
    info.format = format;
    info.samples = sampleCount;
    info.usage = usage;
    return info;
}

void Device::image(Image& out, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                   VkSampleCountFlagBits sampleCount, uint32_t levels, uint32_t depth) {
    auto info = imageInfo(extent, format, usage, sampleCount, levels, depth);
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    checkAllocation(info,"Allocate target");
    check(vmaCreateImage(allocator, &info, &alloc, &out.handle, &out.allocation, nullptr), "Allocate target");
    out.view = defaultView(out.handle, info);
}

VkImageView Device::defaultView(VkImage image, const VkImageCreateInfo& info) {
    const auto aspect = info.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT ?
        VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    return imageView(image, info.format, aspect, 0, info.mipLevels,
                     info.imageType == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D);
}

VkImageView Device::imageView(VkImage image, VkFormat format, VkImageAspectFlags aspect,
                              uint32_t baseLevel, uint32_t levels, VkImageViewType type) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = type;
    info.format = format;
    info.subresourceRange = {aspect, baseLevel, levels, 0, 1};
    VkImageView view{};
    check(vkCreateImageView(handle, &info, nullptr, &view), "Create image view");
    return view;
}

void Device::destroy(Image& image) {
    vkDestroyImageView(handle, image.view, nullptr);
    if (image.handle) {
        if (image.sharedBytes) vkDestroyImage(handle, image.handle, nullptr);
        else vmaDestroyImage(allocator, image.handle, image.allocation);
    }
    image = {};
}

void Device::destroy(Buffer& buffer) {
    if (buffer.handle)
        vmaDestroyBuffer(allocator, buffer.handle, buffer.allocation);
    buffer = {};
}

void Device::reconnect(SDL_Window& window) {
    if (surface) SDL_Vulkan_DestroySurface(instance,surface,nullptr);
    surface = {};
    VkSurfaceKHR candidate{};
    if (!SDL_Vulkan_CreateSurface(&window,instance,nullptr,&candidate))
        throw std::runtime_error(std::string("Recreate window surface failed: ")+SDL_GetError());
    VkBool32 supported = VK_FALSE;
    const auto result = vkGetPhysicalDeviceSurfaceSupportKHR(gpu,family,candidate,&supported);
    if (result != VK_SUCCESS || !supported) {
        SDL_Vulkan_DestroySurface(instance,candidate,nullptr);
        check(result,"Check replacement surface support");
        throw std::runtime_error("New window surface requires another presentation queue. Recreate the renderer.");
    }
    surface = candidate;
}

Device::~Device() {
    pipelines.destroy(handle,!faults.lost());
    if (allocator)
        vmaDestroyAllocator(allocator);
    if (handle)
        vkDestroyDevice(handle, nullptr);
    if (surface)
        SDL_Vulkan_DestroySurface(instance, surface, nullptr);
    if (messenger)
        destroyMessenger(instance, messenger, nullptr);
    if (instance)
        vkDestroyInstance(instance, nullptr);
}

} // namespace cosmic::vk
