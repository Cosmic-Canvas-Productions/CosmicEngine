#pragma once
#include <vulkan/vulkan.h>

#include <filesystem>
#include <mutex>
#include <cstddef>
#include <cstdint>

namespace cosmic::vk {

// A default Vulkan cache is internally synchronized for concurrent builds.
// The host serializes feedback counters only and joins before teardown.
// The driver owns the binary format. Cache contents are always optional.
class PipelineCache {
public:
    void init(VkDevice device, VkPhysicalDevice gpu, const std::filesystem::path& directory, bool report);
    void record(const VkPipelineCreationFeedback& feedback);
    // The Studio display path calls this only after a successful frame,
    // with all pipeline creation workers joined.
    void afterDisplay(VkDevice device) noexcept {
        if (!awaitingDisplay) return;
        awaitingDisplay = false;
        persist(device,true,false);
    }
    void destroy(VkDevice device, bool save) noexcept;
    VkPipelineCache handle{};

private:
    void persist(VkDevice device, bool save, bool final) noexcept;
    VkPhysicalDeviceProperties properties{};
    std::filesystem::path file;
    std::mutex feedbackMutex;
    bool profile{}, awaitingDisplay{};
    uint32_t created{}, hits{}, valid{}, savedMisses{};
    uint64_t nanoseconds{};
    size_t loaded{}, persisted{};
    uint64_t previousHash{};
};

} // namespace cosmic::vk
