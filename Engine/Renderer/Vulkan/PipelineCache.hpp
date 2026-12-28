#pragma once
#include "PipelineBlob.hpp"

#include <filesystem>
#include <mutex>

namespace cosmic::vk {

// Cache groups are scoped to one logical device. Vulkan synchronizes
// concurrent builds in the same group. The host serializes only lookup,
// lazy initialization and counters. Publication requires joined workers.
class PipelineCache {
public:
    void init(VkDevice device, VkPhysicalDevice gpu, const std::filesystem::path& directory, bool report);
    VkPipelineCache acquire(VkDevice device, pipeline_files::Key key);
    bool hasArchive() const noexcept { return initialBytes!=0; }
    void record(VkPipelineCache used, const VkPipelineCreationFeedback& feedback);
    void afterDisplay(VkDevice device) noexcept {
        if (!awaitingDisplay) return;
        awaitingDisplay = false;
        persist(device,true,false);
    }
    void destroy(VkDevice device, bool save) noexcept;

private:
    struct Group {
        pipeline_files::Key key{};
        VkPipelineCache handle{};
        pipeline_files::CacheVersion known{};
        uint64_t lastUse{};
        bool dirty{};
    };
    void initialize(Group& group, VkDevice device, std::istream& input, const pipeline_files::Archive& archive);
    bool mergeSibling(Group& group, VkDevice device, std::istream& input, const pipeline_files::Archive& archive);
    void publish(VkDevice device);
    void persist(VkDevice device, bool save, bool final) noexcept;
    VkPhysicalDeviceProperties properties{};
    std::filesystem::path file;
    std::mutex feedbackMutex;
    bool profile{}, awaitingDisplay{}, legacy{};
    uint32_t created{}, hits{}, valid{};
    uint64_t nanoseconds{}, activity{}, published{}, initialBytes{}, evictions{};
    size_t loaded{}, count{};
    std::array<Group,pipeline_files::maxGroups> groups{};
    decltype(pipeline_files::Directory::legacyKeys) legacyKeys{};
};

} // namespace cosmic::vk
