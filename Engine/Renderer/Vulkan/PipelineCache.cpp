#include "PipelineCache.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <ranges>

namespace cosmic::vk {
namespace {
namespace fs = std::filesystem;
using namespace pipeline_files;

// A renderer can outlive another viewport's first frame. Serialize the
// read/merge/replace sequence within this process, never pipeline builds.
std::mutex snapshotMutex;

uint64_t diskBytes(const fs::path& file) noexcept {
    std::error_code ec;
    auto size=fs::file_size(file,ec);
    return ec ? 0 : size;
}

// Stream each verified group directly into an unpublished file. In
// particular, VK_INCOMPLETE can return a few bytes in a very large buffer.
// No such buffer is kept alive while staging the next group.
class Snapshot {
    fs::path temporary;
    std::ofstream output;
    bool owned{};
public:
    explicit Snapshot(const fs::path& path) : temporary(path) {
        std::error_code ec;
        fs::create_directories(path.parent_path(),ec);
        if (ec) return;
        temporary += "."+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".tmp";
        output.open(temporary,std::ios::binary|std::ios::noreplace);
        if (!output) return;
        owned=true;
        output.seekp(sizeof(Header)+prefix);
    }
    ~Snapshot() {
        if (!owned) return;
        if (output.is_open()) output.close();
        std::error_code ec;
        fs::remove(temporary,ec);
    }
    explicit operator bool() const { return owned && bool(output); }
    void write(const Payload& blob) {
        output.write(reinterpret_cast<const char*>(blob.data()),std::streamsize(blob.size()));
    }
    bool publish(const fs::path& path, const Archive& archive, uint32_t driver) {
        if (!output || output.tellp()!=std::streamoff(sizeof(Header)+prefix+archive.bytes)) return false;
        output.seekp(0);
        if (!archive.writeHeader(output,driver)) return false;
        output.close();
        if (!output) return false;
        std::error_code ec;
        fs::rename(temporary,path,ec);
        if (!ec) owned=false;
        return !ec;
    }
};

// Pure hits update one advisory block instead of rewriting every binary.
// Recheck the directory on the same stream before changing the hint.
void touchCache(const fs::path& path, const VkPhysicalDeviceProperties& gpu, const Archive& archive) {
    std::fstream output(path,std::ios::binary|std::ios::in|std::ios::out);
    if (!output) return;
    const auto current=readArchive(output,gpu);
    if (!current.count || current.legacy || digest(current.index)!=digest(archive.index)) return;
    auto hint=archive.usage;
    hint.hash=archive.orderHash();
    output.seekp(sizeof(Header)+sizeof(Directory));
    output.write(reinterpret_cast<const char*>(&hint),sizeof(hint));
}

VkPipelineCache create(VkDevice device, const Payload& data) {
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize=data.size();
    info.pInitialData=data.empty() ? nullptr : data.data();
    VkPipelineCache result{};
    return vkCreatePipelineCache(device,&info,nullptr,&result)==VK_SUCCESS ? result : VK_NULL_HANDLE;
}

size_t available(VkDevice device, VkPipelineCache handle) {
    size_t bytes{};
    if (handle && vkGetPipelineCacheData(device,handle,&bytes,nullptr)==VK_SUCCESS &&
        bytes>sizeof(VkPipelineCacheHeaderVersionOne)) return bytes;
    return 0;
}
} // namespace

void PipelineCache::init(VkDevice device, VkPhysicalDevice gpu, const fs::path& directory, bool report) {
    profile=report;
    vkGetPhysicalDeviceProperties(gpu,&properties);
    if (directory.empty()) return;
    try {
        file=directory / ("vk-"+std::to_string(properties.vendorID)+"-"+
                          std::to_string(properties.deviceID)+"-"+std::to_string(sizeof(void*)*8)+".cache");
        std::lock_guard guard(snapshotMutex);
        initialBytes=diskBytes(file);
        std::ifstream input(file,std::ios::binary);
        const auto archive=readArchive(input,properties);
        legacyKeys=archive.index.legacyKeys;
        if (archive.legacy) {
            // A v1 seed has no routing metadata. Reuse its native handle
            // during the first batch and learn keys for a later migration.
            initialize(groups[0],device,input,archive);
            legacy=loaded!=0;
            count=1;
        }
    } catch (const std::exception& e) {
        std::clog << "Pipeline cache read skipped (" << e.what() << ")\n";
    }
}

void PipelineCache::initialize(Group& group,VkDevice device,std::istream& input,const Archive& archive) {
    const auto slot=archive.find(group.key);
    if (slot<archive.count && archive.index.entries[slot].version.bytes<=limit-loaded) {
        const auto data=readGroup(input,archive,slot,properties);
        if (!data.empty()) {
            // A driver-rejected seed must not block replacement by a fresh cache.
            group.known=archive.index.entries[slot].version;
            group.handle=create(device,data);
            if (group.handle) {
                loaded+=data.size();
                return;
            }
        }
    }
    group.handle=create(device,{});
    group.dirty=group.handle && !file.empty();
}

VkPipelineCache PipelineCache::acquire(VkDevice device, Key key) {
    std::lock_guard guard(feedbackMutex);
    if (file.empty()) key=common;
    if (key!=common) {
        if (legacy && std::ranges::find(legacyKeys,key)==legacyKeys.end()) {
            const auto free=std::ranges::find(legacyKeys,common);
            if (free!=legacyKeys.end()) *free=key;
        }
        if (std::ranges::find(legacyKeys,key)!=legacyKeys.end()) key=common;
    }
    auto live=std::span(groups).first(count);
    auto slot=std::ranges::find(live,key,&Group::key);
    if (slot!=live.end()) {
        slot->lastUse=++activity;
        if (!file.empty()) awaitingDisplay=true;
        return slot->handle;
    }
    // A pathological sequence of live libraries must not create unlimited
    // handles. The driver still resolves the full pipeline key in this case.
    if (count==groups.size()) {
        groups[0].lastUse=++activity;
        awaitingDisplay=true;
        return groups[0].handle;
    }
    auto& group=groups[count++];
    group.key=key;
    group.lastUse=++activity;
    if (file.empty()) {
        group.handle=create(device,{});
        return group.handle;
    }
    try {
        std::lock_guard lock(snapshotMutex);
        std::ifstream input(file,std::ios::binary);
        initialize(group,device,input,readArchive(input,properties));
    } catch (const std::exception& e) {
        std::clog << "Pipeline cache read skipped (" << e.what() << ")\n";
        group.handle=create(device,{});
        group.dirty=group.handle!=VK_NULL_HANDLE;
    }
    awaitingDisplay=true;
    return group.handle;
}

void PipelineCache::record(VkPipelineCache used, const VkPipelineCreationFeedback& feedback) {
    std::lock_guard guard(feedbackMutex);
    ++created;
    if (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) {
        ++valid;
        nanoseconds += feedback.duration;
        if (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) {
            ++hits;
            return;
        }
    }
    // Unknown feedback is a miss. Consume the request once even if the
    // directory is read-only, so steady-state frames never retry disk I/O.
    if (!file.empty() && used) {
        for (auto& group:std::span(groups).first(count))
            if (group.handle==used) group.dirty=true;
        awaitingDisplay=true;
    }
}

bool PipelineCache::mergeSibling(Group& group, VkDevice device, std::istream& input, const Archive& archive) {
    const auto slot=archive.find(group.key);
    const auto data=readGroup(input,archive,slot,properties,group.known);
    if (data.empty()) return !archive.count || bool(input);

    // Handles are local to the logical device. Only merge the corresponding
    // group. Unrelated groups remain on disk until a workload requests them.
    const auto sibling=create(device,data);
    if (!sibling) return false;
    const auto result=vkMergePipelineCaches(device,group.handle,1,&sibling);
    vkDestroyPipelineCache(device,sibling,nullptr);
    if (result!=VK_SUCCESS) return false;
    group.known=archive.index.entries[slot].version;
    return true;
}

void PipelineCache::publish(VkDevice device) {
    std::lock_guard guard(snapshotMutex);
    std::ifstream input(file,std::ios::binary);
    auto archive=readArchive(input,properties);
    if (!input && diskBytes(file)) {
        std::clog << "Pipeline cache read skipped, keeping the previous snapshot\n";
        return;
    }
    std::vector<Group*> active;
    bool changed=false;
    for (auto& group:std::span(groups).first(count)) {
        if (!group.handle || group.lastUse<=published) continue;
        active.push_back(&group);
        if (group.dirty && !mergeSibling(group,device,input,archive)) {
            std::clog << "Pipeline cache merge skipped, keeping the previous snapshot\n";
            return;
        }
        if (group.dirty || archive.find(group.key)==archive.count) changed=true;
    }
    std::ranges::sort(active,{},&Group::lastUse);
    const auto oldOrder=archive.usage.order;
    for (const auto* group:active) archive.touch(group->key);
    if (!changed) {
        input.close();
        if (!archive.legacy && archive.usage.order!=oldOrder) touchCache(file,properties,archive);
        published=activity;
        return;
    }

    // New or changed groups get first claim. Cold entries follow the last
    // successful access order, even when another viewport wrote them.
    Snapshot snapshot(file);
    if (!snapshot) {
        std::clog << "Pipeline cache write skipped\n";
        return;
    }
    Archive next;
    bool completeCommon=true;
    auto retain=[&](Key key,const Payload& blob,CacheVersion version) {
        if (blob.empty() || !next.append(key,version)) return false;
        snapshot.write(blob);
        return true;
    };
    auto copy=[&](size_t slot) {
        const auto& entry=archive.index.entries[slot];
        return entry.version.bytes<=capacity-next.bytes &&
            retain(entry.key,readGroup(input,archive,slot,properties),entry.version);
    };
    // A saturated legacy cache can comprise almost the entire budget.
    // Place active material groups before it so it cannot starve them on
    // every restart. The shared group still precedes every cold group.
    std::ranges::stable_partition(active,[](const Group* g){ return g->key==common; });
    for (auto* group:active | std::views::reverse) {
        const auto old=archive.find(group->key);
        if (!group->dirty && old<archive.count && copy(old)) continue;
        // Even a header-only driver response can fall back to an older
        // snapshot in the cold pass. It must not inherit new aliases.
        if (group->key==common) completeCommon=false;
        const size_t bytes=available(device,group->handle);
        size_t written=snapshotSize(bytes,capacity-next.bytes);
        if (!written) continue;
        Payload blob(written);
        const auto result=vkGetPipelineCacheData(device,group->handle,&written,blob.data());
        if ((result!=VK_SUCCESS && result!=VK_INCOMPLETE) || written>blob.size()) {
            std::clog << "Pipeline cache snapshot skipped, keeping the previous snapshot\n";
            return;
        }
        blob.resize(written);
        if (!compatible(properties,blob)) continue;
        if (profile && written<bytes)
            std::cout << "Bounded pipeline snapshot " << written << " of " << bytes << " bytes\n";
        const CacheVersion version{written,checksum(blob)};
        if (retain(group->key,blob,version) && group->key==common)
            completeCommon=result==VK_SUCCESS && written==bytes;
    }
    for (size_t i=0;i<archive.count;++i) {
        const size_t slot=archive.usage.order[i];
        const auto key=archive.index.entries[slot].key;
        if (next.find(key)==next.count) copy(slot);
    }
    if (!next.count || (archive.count && !input)) return;
    next.inheritAliases(legacyKeys,completeCommon);
    next.inheritAliases(archive.index.legacyKeys,completeCommon);
    input.close();
    if (!snapshot.publish(file,next,properties.driverVersion)) {
        std::clog << "Pipeline cache write skipped\n";
        return;
    }
    for (size_t i=0;i<archive.count;++i)
        if (next.find(archive.index.entries[i].key)==next.count) ++evictions;
    for (auto* group:active) {
        const auto i=next.find(group->key);
        // A clean group copied from another viewport may contain binaries
        // this handle has never seen. It still needs a merge on its next miss.
        if (i<next.count && (group->dirty || archive.find(group->key)==archive.count))
            group->known=next.index.entries[i].version;
        group->dirty=false;
    }
    legacy=false;
    legacyKeys=next.index.legacyKeys;
    published=activity;
}

void PipelineCache::persist(VkDevice device, bool save, bool final) noexcept {
    try {
        if (save && !file.empty() && activity!=published) publish(device);
        if (final && profile) {
            uint64_t bytes{};
            if (save) for (const auto& group:std::span(groups).first(count)) bytes+=available(device,group.handle);
            std::cout << "Pipeline cache " << loaded << " bytes loaded, " << bytes << " bytes available, "
                      << hits << " application hits across " << valid << " reported / " << created
                      << " pipelines, " << double(nanoseconds)/1e6 << " ms driver time\n";
            if (!file.empty())
                std::cout << "Pipeline archive " << initialBytes << " initial bytes, " << diskBytes(file)
                          << " final bytes, " << evictions << " groups evicted\n";
        }
    } catch (const std::exception& e) {
        std::clog << "Pipeline cache save skipped (" << e.what() << ")\n";
    }
}

void PipelineCache::destroy(VkDevice device, bool save) noexcept {
    persist(device,save,true);
    for (auto& group:std::span(groups).first(count)) {
        if (group.handle) vkDestroyPipelineCache(device,group.handle,nullptr);
        group.handle=VK_NULL_HANDLE;
    }
    count=0;
}

} // namespace cosmic::vk
