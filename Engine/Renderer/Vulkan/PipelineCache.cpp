#include "PipelineCache.hpp"

#include "PipelineBlob.hpp"

#include <chrono>
#include <fstream>
#include <iostream>

namespace cosmic::vk {
namespace {
namespace fs = std::filesystem;
using namespace pipeline_files;

bool storeCache(const fs::path& path, const Header& header, const Payload& data) {
    std::error_code ec;
    fs::create_directories(path.parent_path(),ec);
    if (ec) return false;
    auto temporary = path;
    temporary += "."+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".tmp";
    std::ofstream output(temporary,std::ios::binary|std::ios::noreplace);
    if (!output) return false;
    output.write(reinterpret_cast<const char*>(&header),sizeof(header));
    output.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    output.close();
    if (output) {
        fs::rename(temporary,path,ec);
        if (!ec) return true;
    }
    fs::remove(temporary,ec);
    return false;
}
} // namespace

void PipelineCache::init(VkDevice device, VkPhysicalDevice gpu, const fs::path& directory, bool report) {
    profile = report;
    vkGetPhysicalDeviceProperties(gpu,&properties);
    Payload data;
    if (!directory.empty()) {
        try {
            file = directory / ("vk-"+std::to_string(properties.vendorID)+"-"+
                                std::to_string(properties.deviceID)+"-"+std::to_string(sizeof(void*)*8)+".cache");
            std::ifstream input(file,std::ios::binary);
            data = readCache(input,properties,&previousHash);
        } catch (const std::exception& e) {
            std::clog << "Pipeline cache read skipped (" << e.what() << ")\n";
        }
    }
    awaitingDisplay = !file.empty();
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (!data.empty()) {
        info.initialDataSize = data.size();
        info.pInitialData = data.data();
        if (vkCreatePipelineCache(device,&info,nullptr,&handle) == VK_SUCCESS) {
            persisted = loaded = data.size();
            return;
        }
        // Even a well-formed blob can be rejected by the current driver.
        info.initialDataSize = 0;
        info.pInitialData = nullptr;
    }
    if (vkCreatePipelineCache(device,&info,nullptr,&handle) != VK_SUCCESS) handle = VK_NULL_HANDLE;
}

void PipelineCache::record(const VkPipelineCreationFeedback& feedback) {
    std::lock_guard guard(feedbackMutex);
    ++created;
    if (!(feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT)) return;
    ++valid;
    nanoseconds += feedback.duration;
    hits += (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) ? 1u : 0u;
}

void PipelineCache::persist(VkDevice device, bool save, bool final) noexcept {
    if (!handle) return;
    try {
        size_t bytes = 0;
        // A confirmed application cache hit cannot introduce a missing
        // pipeline. Unknown feedback always counts as a miss. Once Studio
        // has saved after its first display, avoid fetching and hashing
        // the entire blob again unless another pipeline needed a build.
        const uint32_t misses = created - hits;
        const bool changed = !file.empty() && (persisted == 0 || misses != savedMisses);
        if (save && (changed || (profile && final)) &&
            vkGetPipelineCacheData(device,handle,&bytes,nullptr) == VK_SUCCESS &&
            changed && bytes > sizeof(VkPipelineCacheHeaderVersionOne)) {
            // vkGetPipelineCacheData may emit a reusable subset when the
            // supplied storage is smaller than the full driver cache. Only
            // the driver can trim the contents of its opaque payload.
            size_t written = snapshotSize(bytes,loaded);
            Payload data(written);
            const auto result = vkGetPipelineCacheData(device,handle,&written,data.data());
            if ((result == VK_SUCCESS || result == VK_INCOMPLETE) && written <= data.size() &&
                written > sizeof(VkPipelineCacheHeaderVersionOne)) {
                if (final && profile && written < bytes)
                    std::cout << "Bounded pipeline snapshot " << written << " of " << bytes << " bytes\n";
                data.resize(written);
                Header header;
                header.driver = properties.driverVersion;
                header.bytes = written;
                header.hash = checksum(data);
                if (compatible(properties,data)) {
                    if ((persisted == written && previousHash == header.hash) || storeCache(file,header,data)) {
                        persisted = written;
                        previousHash = header.hash;
                        savedMisses = misses;
                    } else {
                        std::clog << "Pipeline cache write skipped\n";
                    }
                }
            }
        }
        if (final && profile)
            std::cout << "Pipeline cache " << loaded << " bytes loaded, " << bytes << " bytes available, "
                      << hits << " application hits across " << valid << " reported / " << created
                      << " pipelines, " << double(nanoseconds)/1e6 << " ms driver time\n";
    } catch (const std::exception& e) {
        std::clog << "Pipeline cache save skipped (" << e.what() << ")\n";
    }
}

void PipelineCache::destroy(VkDevice device, bool save) noexcept {
    if (!handle) return;
    persist(device,save,true);
    vkDestroyPipelineCache(device,handle,nullptr);
    handle = VK_NULL_HANDLE;
}

} // namespace cosmic::vk
