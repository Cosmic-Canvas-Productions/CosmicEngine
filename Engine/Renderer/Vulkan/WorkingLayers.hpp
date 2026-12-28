#pragma once

#include <Renderer/Renderer.hpp>
#include <algorithm>
#include <stdexcept>

namespace cosmic::vk {

// Native maps live in independently paged mip chains. Only a source
// without native data or a direct game-side pixel override needs an
// array slice. Never change the logical indices used by authored assets,
// texture patches, feedback or the native directory.
class WorkingLayers {
public:
    static constexpr uint32_t absent=UINT32_MAX;

    WorkingLayers()=default;
    WorkingLayers(uint32_t count,uint32_t limit,const NativeTextures* source,bool streaming,
                  bool compactNative=false) {
        if (!count || !limit) throw std::invalid_argument("Invalid working texture layout");
        if (count<=limit && !compactNative) {
            initial=allocated=count;
            return;
        }
        if (!source || source->layers.size()!=count || count>maxMaterialSources)
            throw std::invalid_argument("Too many working texture layers for the device");
        indices.assign(count,absent);
        for (uint32_t i=0;i<count;++i) {
            if (source->layers[i].active) continue;
            if (initial==limit)
                throw std::invalid_argument("Non-native textures exceed device array capacity");
            indices[i]=initial++;
            owners.push_back(i);
        }
        // Keep one initialized slice for a valid descriptor even if
        // every material samples the native atlas. Its slot can be
        // reused by the first explicit working texture override.
        const auto firstFree=initial;
        if (!initial) {
            owners.push_back(0);
            initial=1;
        }
        allocated=streaming ? initial : limit;
        if (!streaming)
            for (auto i=limit;i>firstFree;--i) free.push_back(i-1);
    }

    uint32_t uploadCount() const { return initial; }
    uint32_t capacity() const { return allocated; }
    uint32_t owner(uint32_t slice) const { return owners.empty() ? slice : owners.at(slice); }
    uint32_t slot(uint32_t logical) const { return indices.empty() ? logical : indices.at(logical); }
    uint32_t logicalIndex(float value) const {
        const auto count=indices.empty() ? allocated : uint32_t(indices.size());
        if (!(value>=0 && value<float(count)) || value!=float(uint32_t(value)))
            throw std::invalid_argument("Invalid material texture layer");
        return uint32_t(value);
    }

    // Custom shaders can use an arbitrary first parameter. Interpret it
    // as an index only when remapping. Voxelization always requests the
    // permanent array, even if a camera uses transient detail slots.
    float shaderLayer(float value,std::span<const float> detail={}) const {
        if (indices.empty() && detail.empty()) return value;
        const auto logical=logicalIndex(value);
        if (!detail.empty()) {
            if (logical>=detail.size()) throw std::invalid_argument("Missing material texture mapping");
            if (indices.empty() || detail[logical]>=0) return detail[logical];
        }
        const auto slice=slot(logical);
        // A native-only channel never samples the zero placeholder.
        // Negative addresses select the permanent low mip array.
        if (slice==absent) return 0.f;
        return detail.empty() ? float(slice) : -float(slice+1u);
    }
    std::span<const uint32_t> mapping() const { return indices; }
    uint64_t revision() const { return generation; }

    // Mutate a private copy during replacement. Publish the entire map
    // only after the queue has accepted all pixel and flag changes.
    void overridePixels(uint32_t logical,bool useWorking) {
        if (indices.empty()) return;
        auto& slice=indices.at(logical);
        if (useWorking==(slice!=absent)) return;
        if (useWorking) {
            if (free.empty())
                throw std::length_error("Concurrent raw texture overrides exceed device array capacity");
            slice=free.back();
            free.pop_back();
        } else {
            free.push_back(slice);
            slice=absent;
        }
        ++generation;
    }

private:
    uint32_t initial{},allocated{};
    uint64_t generation{};
    std::vector<uint32_t> indices,owners,free;
};

} // namespace cosmic::vk
