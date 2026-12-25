#pragma once

#include "Mesh.hpp"
#include <atomic>
#include <filesystem>
#include <memory_resource>
#include <span>
#include <stop_token>
#include <vector>

namespace cosmic {

// Sparse deep orthographic cards. One map per immutable primitive, shared by
// every instance. Project along the triangle's dominant local axis. A texel
// may carry several distinct surface layers: retain backs, folds and recesses.
struct SurfaceAtlas {
    // Share exact projection and degeneracy decisions between the bake
    // and its work-budget validator. A negative axis denotes zero area.
    static int projectionAxis(glm::vec3 a,glm::vec3 b,glm::vec3 c,glm::vec3& face);
    static constexpr uint32_t pageSide = 8;
    static constexpr uint32_t maxTexels = 0x00ffffff;
    // Ordinary pages pack a 24-bit start and an 8-bit layer count per
    // cell. When a cell needs more space, the page stores 65 consecutive
    // sample offsets instead. Both forms use the same sample payload.
    static constexpr uint32_t widePage = 0x80000000u;
    static constexpr uint32_t pageAddress = widePage-1;
    struct Range {
        MeshRange mesh;
        float density; // local units to texels
        uint32_t projection; // 3 x 5 words followed by 2 bits per triangle
        uint32_t samples; // packed (triangle, barycentrics) pairs
        uint32_t count;
    };
    struct Request {
        MeshRange mesh;
        float density;
        // An unlit binding needs a range for primitive lookup, but no
        // samples. Empty ranges follow the renderer's uncached path.
        bool capture = true;
        MeshTopology topology{};
    };
    // Share across concurrent bakes for one import. Scratch is returned as
    // each section finishes. The byte allowance covers all emitted ranges
    // and words. Discard the batch or reset its allowance after a failure.
    struct BakeBudget {
        std::pmr::memory_resource& scratch;
        std::atomic_uint64_t available;
    };

    std::vector<Range> ranges;
    std::vector<uint32_t> words;
    uint32_t pages{}, texels{};
    uint64_t bytes() const noexcept {
        return ranges.size()*sizeof(Range)+words.size()*sizeof(uint32_t);
    }
    static SurfaceAtlas bake(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                             std::span<const Request> requests, std::stop_token stop = {});
    void append(std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                std::span<const Request> requests, std::stop_token stop = {}, BakeBudget* budget = nullptr);
    // Imported meshes are cooked independently in mesh-local index space.
    // Validate untrusted packed addresses, then relocate only the small
    // page directories when combining a model for renderer upload.
    void validate(std::span<const MeshRange> sections, float density, std::stop_token stop = {},
                  std::span<const MeshTopology> modes = {}) const;
    void appendCooked(const SurfaceAtlas& mesh, uint32_t firstIndex, std::stop_token stop = {},
                      std::span<const MeshTopology> modes = {});
    void save(const std::filesystem::path& path) const;
    static SurfaceAtlas load(const std::filesystem::path& path, std::span<const MeshPrimitive> primitives);
};

static_assert(sizeof(SurfaceAtlas::Range) == 24);
} // namespace cosmic
