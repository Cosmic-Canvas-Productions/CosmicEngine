#pragma once

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <Renderer/Visibility.hpp>
#include "PipelineCache.hpp"
#include "FaultTracker.hpp"
#include "PresentationClock.hpp"

#include <atomic>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

struct SDL_Window;

namespace cosmic::vk {

inline constexpr VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
inline constexpr VkFormat referenceFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
inline std::atomic_uint errors{0};

struct SurfaceChange : std::runtime_error {
    SurfaceChange(const std::string& message, VkResult value) : std::runtime_error(message), result(value) {}
    VkResult result;
};
void check(VkResult result, const char* operation);
void validateDisplayShader(std::span<const uint32_t> code);

template<class T, class Query>
std::vector<T> enumerate(Query query) {
    for (unsigned attempt = 0; ; ++attempt) {
        uint32_t count = 0;
        check(query(&count,nullptr),"Query count");
        if (!count) return {};
        std::vector<T> items(count);
        const auto result = query(&count,items.data());
        // The format or presentation mode list can grow between calls.
        if (result == VK_INCOMPLETE && attempt < 7) continue;
        check(result,"Query items");
        items.resize(count);
        return items;
    }
}

struct Buffer {
    VkBuffer handle{};
    VmaAllocation allocation{};
    void* mapped{};
};

class TargetBatch;

VkImageCreateInfo imageInfo(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                            VkSampleCountFlagBits samples, uint32_t levels, uint32_t depth);

struct Image {
    VkImage handle{};
    VmaAllocation allocation{};
    VkImageView view{};
    // Nonzero for images borrowing a range of a frame slot's allocation.
    VkDeviceSize sharedBytes{}, offset{};
};

constexpr VkPrimitiveTopology listTopology(uint32_t width) {
    return width==1 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST :
           width==2 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

enum class Raster { Forward, Blended, Shadow, CutoutShadow, Visibility, CutoutVisibility,
                    GBuffer, Resolve, Lighting, Overlay, Display, Scatter, Pick, DecalHistory, Canvas,
                    TransmissionR, TransmissionG, TransmissionB,
                    OverlayTransmissionR, OverlayTransmissionG, OverlayTransmissionB,
                    TransmissionDual, OverlayTransmissionDual };

// Optional inline tracing. Only the acceleration structure entry points
// are extension commands. No ray tracing pipeline or SBT is required.
struct RayDevice {
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    PFN_vkCreateAccelerationStructureKHR create{};
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes{};
    PFN_vkGetAccelerationStructureDeviceAddressKHR address{};
    PFN_vkCmdBuildAccelerationStructuresKHR build{};

    explicit operator bool() const { return create != nullptr; }
    void load(VkDevice device);
};

class PipelineBatch;

// Shader and render-target choices for the currently loaded library.
// A blocking replacement can stage different choices on the same logical
// device and restore the old profile atomically if creation fails.
struct RenderProfile {
    static constexpr uint32_t materialSamplers = 13;
    // Two load-only native texture arrays and the per-frame transmission backdrop.
    static constexpr uint32_t materialImages = materialSamplers+3;
    static constexpr uint32_t deferredImages = 14;
    static constexpr uint32_t visibilityImages = deferredImages+1;
    bool opaqueQueries{}, thinSheets = true, angularEmitters = true;
    bool extendedMaterials = true, vertexTints{}, nativeTextures{}, pullRasterUVs{};
    uint32_t nativeMaps{}, attributeFlags{}, additionalMaterialFeatures{};
    bool transmissiveMaterials{};
    bool clearcoatMaterials{}, opticalLayers{};
    uint32_t streamTextures{}; // 0 resident, 1 full/coarse, 2 full/half/coarse
    LocalLights localLights = LocalLights::Mixed;
    uint32_t rasterLightSamples{};
    VkFormat cameraFormat = hdrFormat;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};

class GeometryUpload;
class Device : public RenderProfile {
public:
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device();
    void init(SDL_Window* window, bool allowRays, const Geometry& geometry, const ShaderPair& shaders,
              const RendererOptions& options);
    std::string applicationName;
    // Requires an idle device and no swapchain bound to the old surface.
    void reconnect(SDL_Window& window);
    void selectCameraFormat();
    MemoryStats memoryStats() const;
    uint64_t allocationLimit{};
    void checkAllocation(VkDeviceSize bytes, const char* operation) const;
    void checkAllocation(const VkBufferCreateInfo& info, const char* operation) const;
    void checkAllocation(const VkImageCreateInfo& info, const char* operation) const;
    bool reportsBudget() const { return memoryBudget; }
    void buffer(Buffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage, bool readback = false);
    void localBuffer(Buffer& out, VkDeviceSize bytes, VkBufferUsageFlags usage);
    struct StaticUpload {
        Buffer& buffer;
        std::span<const std::byte> bytes;
        VkBufferUsageFlags usage;
        // Optional range of the source appended for bind vertices. GPU
        // skinning can store history in that copy, omitting a second one.
        VkDeviceSize tailOffset{}, tailBytes{};
        bool singleTail{};
        VkDeviceSize reserve{}; // Tail initialized by the first GPU update.
    };
    // Unpublished geometry can keep the staging storage and fence until
    // publication. All destinations must outlive the transfer.
    struct StaticTransfer {
        Device* owner{};
        Buffer staging;
        VkCommandPool pool{};
        VkFence done{};
        bool submitted{};
        StaticTransfer() = default;
        StaticTransfer(const StaticTransfer&) = delete;
        StaticTransfer& operator=(const StaticTransfer&) = delete;
        ~StaticTransfer();
    };
    VkCommandBuffer beginTransfer(StaticTransfer& batch);
    void submitTransfer(StaticTransfer& batch, VkCommandBuffer cmd, bool wait);
    void submitReadback(StaticTransfer& batch, VkCommandBuffer cmd);
    void uploadStatic(std::span<const StaticUpload> streams, StaticTransfer* pending = nullptr);
    void image(Image& out, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
               VkSampleCountFlagBits samples, uint32_t levels = 1, uint32_t depth = 1);
    VkImageView defaultView(VkImage image, const VkImageCreateInfo& info);
    VkImageView imageView(VkImage image, VkFormat format, VkImageAspectFlags aspect,
                          uint32_t baseLevel = 0, uint32_t levels = 1, VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D);
    void destroy(Image& image);
    void destroy(Buffer& buffer);
    VkPipeline pipeline(VkPipelineLayout layout, VkFormat format, ShaderPair shaders, Raster pass,
                        std::span<const VkFormat> targets = {},
                        VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                        const RenderProfile* fragmentProfile = nullptr, std::string_view label = "directGraphics",
                        bool cachedOnly = false);
    VkPipeline computePipeline(VkPipelineLayout layout, std::span<const uint32_t> code, VkPipelineCreateFlags flags = 0,
                               const RenderProfile* profile = nullptr, std::string_view label = "directCompute");
    VkDeviceAddress address(VkBuffer buffer) const;
    RayDevice rays;
    PipelineCache pipelines;
    FaultTracker faults;
    PresentCommands presentCommands;
    VkPhysicalDeviceLimits limits{};
    visibility::Capabilities indirect;
    bool anisotropy{}, primitiveId{}, bcTextures{}, pipelineCacheControl{};

    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    VkDevice handle{};
    VkQueue queue{};
    uint32_t family{};
    uint32_t timestampBits{};
    uint32_t maxStorageRange{};
    float timestampPeriod{};
    PFN_vkCmdBeginDebugUtilsLabelEXT beginLabel{};
    PFN_vkCmdEndDebugUtilsLabelEXT endLabel{};
    PFN_vkCmdSetColorWriteMaskEXT setColorWriteMask{};
    bool dualSourceBlend{};
    void reportPipeline(VkPipeline pipeline, std::string_view label, size_t shaderBytes) const;
    VmaAllocator allocator{};
    VkFormat depthFormat{};

private:
    void selectGpu(bool allowRays, const Geometry& geometry, const ShaderPair& shaders,
                   const RendererOptions& options);
    bool memoryBudget{};
    PFN_vkGetPipelineExecutablePropertiesKHR executableProperties{};
    PFN_vkGetPipelineExecutableStatisticsKHR executableStatistics{};
};

} // namespace cosmic::vk
