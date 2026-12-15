#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <istream>
#include <span>
#include <vector>

namespace cosmic::vk::pipeline_files {

constexpr size_t limit = 128u*1024u*1024u;
using Payload = std::vector<std::byte>;

// Leave space for a new generation of pipelines once old and new shaders
// together outgrow the file. The driver selects a valid subset of entries.
constexpr size_t snapshotSize(size_t available, size_t loaded) {
    return available <= limit ? available : loaded ? limit/2 : limit;
}

struct Header {
    std::array<char,8> magic{'C','O','S','P','S','O',1,0};
    uint32_t driver{}, pointerSize{sizeof(void*)};
    uint64_t bytes{}, hash{};
};
static_assert(sizeof(Header) == 32);

inline uint64_t checksum(std::span<const std::byte> bytes) {
    uint64_t hash = 14695981039346656037ull;
    for (auto v : bytes) hash = (hash^std::to_integer<uint8_t>(v))*1099511628211ull;
    return hash;
}

inline bool compatible(const VkPhysicalDeviceProperties& gpu, const Payload& bytes) {
    VkPipelineCacheHeaderVersionOne header{};
    if (bytes.size() <= sizeof(header)) return false;
    std::memcpy(&header,bytes.data(),sizeof(header));
    return header.headerSize == sizeof(header) &&
        header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
        header.vendorID == gpu.vendorID && header.deviceID == gpu.deviceID &&
        std::ranges::equal(gpu.pipelineCacheUUID,header.pipelineCacheUUID);
}

inline Payload readCache(std::istream& input, const VkPhysicalDeviceProperties& gpu, uint64_t* verifiedHash = nullptr) {
    input.seekg(0,std::ios::end);
    if (!input) return {};
    auto size = input.tellg();
    if (size <= std::streamoff(sizeof(Header)) || size > std::streamoff(limit+sizeof(Header))) return {};
    input.seekg(0);
    Header header;
    if (!input.read(reinterpret_cast<char*>(&header),sizeof(header)) || header.magic != Header{}.magic ||
        header.driver != gpu.driverVersion || header.pointerSize != sizeof(void*) ||
        header.bytes != size_t(size)-sizeof(header)) return {};
    Payload data(static_cast<size_t>(header.bytes));
    if (!input.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())) ||
        !compatible(gpu,data) || checksum(data) != header.hash) return {};
    if (verifiedHash) *verifiedHash = header.hash;
    return data;
}

} // namespace cosmic::vk::pipeline_files
