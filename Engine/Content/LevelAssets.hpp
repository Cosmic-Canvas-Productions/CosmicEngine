#pragma once

#include <Content/Library.hpp>
#include <Content/TexturePolicy.hpp>
#include <stdexcept>

namespace cosmic::content {
namespace detail { struct StreamDirectory; struct StreamSelection; }
class CharacterMotion;

struct PayloadLimitExceeded final : std::runtime_error {
    uint64_t active, requested, limit;
    PayloadLimitExceeded(uint64_t used, uint64_t extra, uint64_t maximum);
};

// Bytes here count actual vertex, section, index, chart and pixel arrays,
// excluding metadata, allocator rounding and staging or device copies.
struct StreamUsage {
    uint64_t residentBytes{}, reusedBytes{}, bytesRead{};
    uint32_t geometryStreams{}, pixelStreams{}, reusedMeshes{}, reusedLayers{};
    uint64_t addedBytes() const noexcept { return residentBytes-reusedBytes; }
};

// The editor already owns the full immutable library. Capture only the
// document's dependency mask under the project lock, then assign local
// render slots and share the selected payloads on the graphics worker.
// Sky images remain available to live lighting previews via library().
class SceneAssets final {
public:
    struct Limits {
        uint64_t uploadBytes=UINT64_MAX,solverBytes=UINT64_MAX,gpuBytes{};
        TexturePolicy textures{};
        bool operator==(const Limits&) const = default;
    };
    class Selection {
        friend class SceneAssets;
        LibraryPtr source;
        std::vector<uint8_t> wanted;
    public:
        Selection(LibraryPtr library,const scene::Document& document);
        // Avoid rebuilding alternating appearances only when earlier art
        // cannot displace the current bindings under a project budget.
        void retain(const Selection& previous,const Limits& limits);
        bool operator==(const Selection&) const = default;
    };
    explicit SceneAssets(Selection selected);
    const Selection& selection() const noexcept { return active; }
    const LibraryPtr& library() const noexcept { return active.source; }
    const scene::AssetCatalog& catalog() const noexcept { return library()->catalog(); }
    uint32_t textureSize() const noexcept { return library()->textureSize(); }
    float chartDensity() const noexcept { return library()->chartDensity(); }
    std::span<const Mesh> meshes() const noexcept { return shapes; }
    std::span<const Material> materials() const noexcept { return layers; }
    const StreamUsage& usage() const noexcept { return totals; }
    bool sameLayout(const SceneAssets& other) const noexcept;
private:
    Selection active;
    std::vector<Mesh> shapes;
    std::vector<Material> layers;
    StreamUsage totals;
};

// Counts physical pages, deduplicating aliases. The overlap covers any
// direct transition, even one no current script takes in ordinary play.
struct StreamCosts {
    uint64_t payload{}, upload{};
    bool operator==(const StreamCosts&) const = default;
};
struct StreamPlan {
    uint32_t levels{};
    StreamCosts together, largest, entry;
    uint64_t overlap{};
    // Ordinals within the submitted sequence. The two overlap ordinals
    // can coincide when one level already contains the largest union.
    uint32_t first{}, second{}, uploadLevel{};
    bool operator==(const StreamPlan&) const = default;
};

// Predict exact page and upload bytes without writing or reading a pack.
// Add Start first, then each destination in its registration order. Only
// a compact bit set is retained for each scene. Do not share a mutable
// estimate across threads. Distinct estimates may share a library.
class StreamBudget final {
public:
    static constexpr uint32_t maxLevels=129;
    explicit StreamBudget(LibraryPtr source);
    void add(const scene::Document& scene, std::stop_token cancel = {});
    // Optional directed adjacency matrix in add() order. Empty permits every pair.
    // Positive characterSlots uses the source library's motion by default.
    // Packed geometry can supply a separately loaded rig.
    StreamPlan plan(std::stop_token cancel = {}, std::span<const uint8_t> routes = {},uint32_t characterSlots=0,
                    const CharacterMotion* motion=nullptr) const;
private:
    LibraryPtr library;
    std::vector<std::vector<uint64_t>> levels;
    std::vector<uint64_t> combined;
};

class StreamPack;
class LevelAssets final {
public:
    const StreamUsage& usage() const noexcept;
    // Contiguous staging before texture residency savings or separately
    // authored mesh motion. An indexed game can plan this before opening
    // its rig. An explicit rig also validates the selected geometry.
    uint64_t uploadBytes(uint32_t characterSlots=0,const CharacterMotion* motion=nullptr) const;
    // Dense local slots in persistent ID order. This includes hidden and
    // inactive objects and all original and alternate bindings needed
    // to switch the selected meshes' material variants at runtime.
    std::span<const Mesh> meshes() const noexcept;
    std::span<const Material> materials() const noexcept;
    std::span<const ImageLight> imageLights() const noexcept;
    const scene::AssetCatalog& catalog() const noexcept;
    const Digest& packDigest() const noexcept;
    uint32_t textureSize() const noexcept;
    float chartDensity() const noexcept;
    bool sameSelection(const LevelAssets& other) const noexcept;
    bool contains(const LevelAssets& other) const noexcept;
private:
    friend class StreamPack;
    explicit LevelAssets(std::shared_ptr<const detail::StreamSelection> selected);
    std::shared_ptr<const detail::StreamSelection> data;
};

using LevelAssetsPtr = std::shared_ptr<const LevelAssets>;

// One immutable catalog and one shared payload budget per opened store.
// Multiple concurrent reads are allowed. The returned arrays hold leases
// on that budget until the last reference, including exported spans' owners,
// is released. Mesh and chart arrays are read together and can retire
// independently. No content object stores a reference to a scene or renderer.
class StreamPack final {
public:
    // Create both in an unpublished staging directory. Neither file is ever
    // replaced. The .cpack is byte-compatible with the ordinary loader.
    static void saveNew(const Library& library, const std::filesystem::path& pack,
                        const std::filesystem::path& index, std::stop_token cancel = {});
    // Record the exact logical references of the entry scene and each
    // registered level. A game with 129 scenes needs at most 1.04 MiB of
    // level masks, plus up to 512 KiB for animation bindings and costs.
    // Repacked games may supply motion separately from the geometry.
    static Digest saveGame(const Library& library, const std::filesystem::path& pack,
                         const std::filesystem::path& index, std::span<const std::filesystem::path> files,
                         std::stop_token cancel = {},const CharacterMotion* motion=nullptr);
    static StreamPack open(const std::filesystem::path& pack, const std::filesystem::path& index,
                           uint64_t payloadLimit, std::stop_token cancel = {});

    const scene::AssetCatalog& catalog() const noexcept;
    const Digest& packDigest() const noexcept;
    uint64_t openBytes() const noexcept;
    uint64_t payloadLimit() const noexcept;
    uint64_t activeBytes() const noexcept;
    // High water of charged bytes, including in-progress reservations.
    uint64_t peakBytes() const noexcept;

    // Partial indexes made with saveNew have no registered levels. The
    // following queries need no payload reads. Compute pairwise costs at
    // export or inspection time, outside ordinary player startup. Older
    // indexes omit multi-part bindings and need the accompanying rig.
    uint32_t levelCount() const noexcept;
    void verifyLevel(uint32_t ordinal, const scene::Document& scene, std::stop_token cancel = {}) const;
    StreamCosts together(std::stop_token cancel = {},uint32_t characterSlots=0,
                    const CharacterMotion* motion=nullptr) const;
    StreamPlan plan(std::stop_token cancel = {}, std::span<const uint8_t> routes = {},uint32_t characterSlots=0,
                    const CharacterMotion* motion=nullptr) const;
    LevelAssetsPtr prepareTogether(std::stop_token cancel = {}, WorkBatch* workers = nullptr) const;
    // Load the bindings already recorded for a specific scene. Verify its
    // actual document with verifyLevel before committing the new world.
    LevelAssetsPtr prepareLevel(uint32_t ordinal, const LevelAssetsPtr& previous = {},
                                std::stop_token cancel = {}, WorkBatch* workers = nullptr) const;
    // Validate and count a subset of the installed group from the index
    // alone. These logical usage numbers do not retain CPU page leases.
    StreamUsage preloadedUsage(const scene::Document& scene, std::stop_token cancel = {}) const;

    // Validate all references, reserve only missing physical streams, then
    // read and verify them. Failure never invalidates an existing selection.
    // Worker teams are borrowed for this call. Dedicated WorkBatch teams
    // need exclusive access. Shared scheduler adapters allow overlap.
    LevelAssetsPtr prepare(const scene::Document& scene, const LevelAssetsPtr& previous = {},
                           std::stop_token cancel = {}, WorkBatch* workers = nullptr) const;
private:
    explicit StreamPack(std::shared_ptr<const detail::StreamDirectory> directory);
    LevelAssetsPtr prepareMask(std::span<const uint64_t> mask, const LevelAssetsPtr& previous,
                               std::stop_token cancel, WorkBatch* workers) const;
    std::shared_ptr<const detail::StreamDirectory> data;
};
} // namespace cosmic::content
