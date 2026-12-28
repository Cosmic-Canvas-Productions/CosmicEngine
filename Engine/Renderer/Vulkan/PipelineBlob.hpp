#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <istream>
#include <ostream>
#include <span>
#include <vector>

namespace cosmic::vk::pipeline_files {

constexpr size_t limit = 128u*1024u*1024u;
constexpr size_t maxGroups = 64;
using Payload = std::vector<std::byte>;
using Key = uint64_t;
constexpr Key common = 0;

// A routing hint, never a substitute for Vulkan's own pipeline key. All
// material-free shaders share a cache. Ordinary state and shader changes
// are resolved by the driver even if different pipelines share a group.
constexpr Key materialKey(uint32_t surface, uint32_t layers) {
    return surface | (Key(layers)<<32);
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

struct CacheVersion {
    uint64_t bytes{}, hash{};
    bool operator==(const CacheVersion&) const = default;
};

struct Entry {
    Key key{};
    CacheVersion version{};
};

// A legacy driver cache cannot be split. Remember the active material
// keys it already serves, so converting the envelope preserves warm hits.
struct Directory {
    std::array<Entry,maxGroups> entries{};
    std::array<Key,8> legacyKeys{};
};
static_assert(sizeof(Directory) == maxGroups*24+8*8);

// Touches are optional and independent of the checksummed index. A torn
// update loses at most recency information. It can never select an offset,
// length or checksum used to read a driver payload.
struct Recency {
    std::array<uint8_t,maxGroups> order{};
    uint64_t hash{};
};
static_assert(sizeof(Recency) == maxGroups+8);
constexpr size_t prefix = sizeof(Directory)+sizeof(Recency);
constexpr size_t capacity = limit-sizeof(Header)-prefix;
constexpr auto archiveMagic = std::array<char,8>{'C','O','S','P','S','O',2,0};

// Only v1 measured its budget after the file envelope. All new archives
// count every byte on disk, including the header, directory and LRU hint.
constexpr bool validLength(const Header& header, uint64_t fileBytes) {
    if (fileBytes<=sizeof(Header) || fileBytes-sizeof(Header)!=header.bytes) return false;
    return header.magic==Header{}.magic ? header.bytes<=limit :
           header.magic==archiveMagic && fileBytes<=limit;
}

template<class T> inline uint64_t digest(const T& item) {
    return checksum(std::as_bytes(std::span(&item,1)));
}

// Retain complete groups in priority order. Only an individual cache
// larger than the entire budget may require a driver-produced subset.
constexpr size_t snapshotSize(size_t available, size_t remaining) {
    remaining=std::min(remaining,capacity);
    if (available<=sizeof(VkPipelineCacheHeaderVersionOne)) return 0;
    if (available<=remaining) return available;
    return available>capacity && remaining>sizeof(VkPipelineCacheHeaderVersionOne) ? remaining : 0;
}

struct Archive {
    Directory index{};
    Recency usage{};
    size_t count{}, bytes{};
    bool legacy{};

    size_t find(Key key) const {
        for (size_t i=0;i<count;++i) if (index.entries[i].key==key) return i;
        return count;
    }

    bool append(Key key, CacheVersion version) {
        if (legacy || count==maxGroups || version.bytes<=sizeof(VkPipelineCacheHeaderVersionOne) ||
            version.bytes>capacity-bytes || find(key)!=count) return false;
        index.entries[count]={key,version};
        usage.order[count]=static_cast<uint8_t>(count);
        ++count;
        bytes+=size_t(version.bytes);
        return true;
    }

    // Most recent first. An absent key has no effect on a sibling's file.
    void touch(Key key) {
        const auto i=find(key);
        if (i==count) return;
        const auto start=usage.order.begin();
        const auto current=std::find(start,start+count,uint8_t(i));
        std::rotate(start,current,current+1);
    }

    // A v1 snapshot is indivisible. A driver-supplied partial snapshot
    // cannot tell us which materials survived. Keep no routing aliases in
    // that case, so a missing variant gets a separate cache on the next run.
    void inheritAliases(const decltype(Directory::legacyKeys)& keys, bool complete) {
        if (!complete || find(common)==count) return;
        auto& aliases=index.legacyKeys;
        for (auto key:keys) {
            if (key==common || find(key)!=count || std::ranges::find(aliases,key)!=aliases.end()) continue;
            auto free=std::ranges::find(aliases,common);
            if (free==aliases.end()) return;
            *free=key;
        }
    }

    uint64_t orderHash() const { return digest(usage.order)^digest(index); }

    bool writeHeader(std::ostream& output, uint32_t driver) const {
        Header header{archiveMagic,driver,sizeof(void*),prefix+bytes,digest(index)};
        auto hint=usage;
        hint.hash=orderHash();
        return count && !legacy && bytes<=capacity &&
            output.write(reinterpret_cast<const char*>(&header),sizeof(header)) &&
            output.write(reinterpret_cast<const char*>(&index),sizeof(index)) &&
            output.write(reinterpret_cast<const char*>(&hint),sizeof(hint));
    }
};

// Read a bounded index. Each group has an independent integrity and
// adapter check when used. Unrequested data is never imported into Vulkan.
inline Archive readArchive(std::istream& input, const VkPhysicalDeviceProperties& gpu) {
    input.seekg(0,std::ios::end);
    if (!input) return {};
    const auto size = input.tellg();
    if (size<=std::streamoff(sizeof(Header))) return {};
    input.seekg(0);
    Header header;
    if (!input.read(reinterpret_cast<char*>(&header),sizeof(header)) ||
        header.driver != gpu.driverVersion || header.pointerSize != sizeof(void*) ||
        !validLength(header,uint64_t(std::streamoff(size)))) return {};
    Archive result;
    if (header.magic==Header{}.magic && header.bytes>sizeof(VkPipelineCacheHeaderVersionOne)) {
        result.legacy=true;
        result.count=1;
        result.index.entries[0]={common,{header.bytes,header.hash}};
        result.bytes=size_t(header.bytes);
        return result;
    }
    Directory index;
    Recency hint;
    if (header.bytes<=prefix ||
        !input.read(reinterpret_cast<char*>(&index),sizeof(index)) || digest(index)!=header.hash ||
        !input.read(reinterpret_cast<char*>(&hint),sizeof(hint))) return {};
    result.index.legacyKeys=index.legacyKeys;
    for (const auto& entry:index.entries) {
        if (!entry.version.bytes) break;
        if (!result.append(entry.key,entry.version)) return {};
    }
    if (!result.count || result.bytes+prefix!=header.bytes || digest(result.index)!=header.hash) return {};
    if ((digest(hint.order)^header.hash)==hint.hash) {
        std::array<bool,maxGroups> seen{};
        for (size_t i=0;i<result.count;++i) {
            const size_t slot=hint.order[i];
            if (slot>=result.count || seen[slot]) return result;
            seen[slot]=true;
        }
        result.usage=hint;
    }
    return result;
}

inline Payload readGroup(std::istream& input, const Archive& archive, size_t slot,
                         const VkPhysicalDeviceProperties& gpu, CacheVersion known = {}) {
    if (slot>=archive.count) return {};
    const auto version=archive.index.entries[slot].version;
    // A publisher already owns this seed. An unchanged header permits a
    // skip, never a shortcut around validation of bytes passed to Vulkan.
    if (version==known) return {};
    size_t offset=sizeof(Header)+(archive.legacy ? 0 : prefix);
    for (size_t i=0;i<slot;++i) offset+=size_t(archive.index.entries[i].version.bytes);
    input.seekg(std::streamoff(offset));
    Payload data(size_t(version.bytes));
    if (!input.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())) ||
        !compatible(gpu,data) || checksum(data)!=version.hash) return {};
    return data;
}

} // namespace cosmic::vk::pipeline_files
