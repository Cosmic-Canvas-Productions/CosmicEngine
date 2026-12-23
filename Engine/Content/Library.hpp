#pragma once

#include <Assets/Mesh.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <Core/WorkBatch.hpp>
#include <Scene/AssetCatalog.hpp>
#include <Scene/Prefab.hpp>

#include <array>
#include <optional>
#include <stop_token>

namespace cosmic::content {

// BLAKE3-256 of the bytes actually consumed. A digest identifies a
// revision of a resource. Its persistent asset ID survives that revision.
struct Digest {
    std::array<uint8_t,32> bytes{};
    bool operator==(const Digest&) const = default;
    static Digest compute(std::string_view bytes);
    std::string hex() const;
};

struct File {
    std::string path; // Relative UTF-8 path in the project
    uint64_t size{};
    Digest digest;
};

struct Provenance {
    // The first file is the glTF or GLB. The rest are external resources
    // consumed by this asset. The recipe is shared by the entire library.
    std::vector<uint32_t> files;
    Digest inputs;
};

struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MeshRange> sections;
    uint64_t bytes() const noexcept {
        return vertices.size()*sizeof(Vertex)+indices.size()*sizeof(uint32_t)+sections.size()*sizeof(MeshRange);
    }
};

// Extra controls for the standard renderer. Solid uses weight as its
// wettable fraction, textile as transmission and foliage as a multiplier
// on the thickness texture. Glass represents one parallel-sided pane.
// Emitter weight is the luminance of a white diffuser in cd/m².
enum class SurfaceModel : uint32_t { Solid, Glass, Textile, Foliage, Emitter };
struct SurfaceProfile {
    SurfaceModel model{};
    float weight = 1;
    float ior = 1.52f;
    float opticalDepth{}; // absorption per metre times thickness in metres
    bool operator==(const SurfaceProfile&) const = default;
    glm::vec3 radiance(std::span<const uint8_t> srgb) const;
    bool valid(float cutoff, bool decal) const noexcept {
        if (!(cutoff >= 0 && cutoff <= 1)) return false;
        if (decal) return cutoff == 0 && *this == SurfaceProfile{};
        if (model == SurfaceModel::Glass)
            return cutoff == 0 && weight == 1 && ior >= 1 && ior <= 3 &&
                   opticalDepth >= 0 && opticalDepth <= 10000;
        if (model == SurfaceModel::Emitter)
            return cutoff == 0 && weight >= 0 && weight <= 100000 &&
                   ior == SurfaceProfile{}.ior && opticalDepth == 0;
        return (model == SurfaceModel::Solid || model == SurfaceModel::Textile ||
                model == SurfaceModel::Foliage) && weight >= 0 && weight <= 1 &&
               ior == SurfaceProfile{}.ior && opticalDepth == 0;
    }
};

struct Pixels {
    std::vector<uint8_t> color, surface;
    float cutoff{};
    bool decal{};
    SurfaceProfile profile;
    uint64_t bytes() const noexcept { return color.size()+surface.size(); }
};

// Physical stream assignments are local to one revision and resource kind.
// Several logical assets may reference the payload of the first owner.
struct Storage {
    uint32_t owner{}, slot{};
    bool operator==(const Storage&) const = default;
};

struct Mesh {
    scene::AssetId id{};
    std::vector<scene::AssetId> materials; // One default binding per section
    Provenance origin;
    std::shared_ptr<const Geometry> data;
    uint64_t chartTests{}; // Validated upper bound at this revision's chart density
    std::shared_ptr<const SurfaceAtlas> charts; // Mesh-local. Empty at density zero.
    Bounds bounds{}; // Local extent of indexed vertices only
    Storage storage;
    uint64_t cookedBytes() const noexcept {
        return data->bytes()+(charts ? charts->bytes() : 0);
    }
};

struct Material {
    scene::AssetId id{};
    Provenance origin;
    std::array<Digest,3> channels; // Base color, metallic-roughness, normal
    std::shared_ptr<const Pixels> data;
    Storage storage;
};

// The editor may keep one disposable revision per trusted cache folder.
// Read counts include only an accepted cache file, separate from source I/O.
// An unrecognized file is never replaced. A miss or unsuccessful write
// leaves the result of an otherwise valid source import available.
enum class CacheState : uint32_t { Disabled, Empty, Hit, Changed, Rejected, Unavailable };
struct CacheStats {
    CacheState state{};
    bool writeFailed{};
    uint64_t acceptedBytes{}, writtenBytes{};
};

struct LoadStats {
    uint64_t bytesRead{};
    uint64_t hashOnlyBytes{}; // Subset of source reads made with one chunk of scratch
    uint32_t meshesReused{}, materialsReused{}, imagesDecoded{};
    uint32_t chartsBaked{};
    uint64_t chartBytes{}, cookedBytes{}; // cookedBytes includes charts, geometry and pixel streams
    uint64_t chartScratchPeak{}; // Peak simultaneous temporary projection bytes during this load
    uint64_t imageScratchPeak{}; // Peak live allocations inside the image codecs
    uint64_t payloadBytes{}; // Unique geometry, chart and pixel data, excluding metadata and capacity
    uint32_t geometryStreams{}, pixelStreams{};
    bool packed{};
    CacheStats cache;
};

class Library;
using LibraryPtr = std::shared_ptr<const Library>;
namespace detail { struct Builder; struct CacheIndex; }

// Editor-only placement information. Runtime packs contain the cooked
// resources. They need no editable model tree or glTF parser at playback.
struct ModelSource {
    scene::PrefabInfo info;
    std::optional<uint32_t> sceneIndex;
    uint32_t file{}, meshes{}, materials{}, objects{}; // Includes the group root
    bool operator==(const ModelSource&) const = default;
};

struct SourceSelection {
    std::vector<std::string> meshes; // Exact, unique names. Empty selects the active scene.
    std::optional<uint32_t> scene; // glTF scene index, defaulting to the authored scene or the first
    std::optional<scene::PrefabInfo> model; // Keep a reusable placement in the editable recipe.
};

// A revision prepared from the open recipe and an external model.
// The scene contains only the new source's selected nodes. It carries
// final asset IDs and no preview camera or changes to the open scene.
struct StagedSource {
    LibraryPtr library;
    std::string recipe;
    scene::Document scene;
};

// Reuse a worker team across successive reads, including live edits.
// One operation at a time. The owner may move the work to a loader
// thread after startup. Simple pack reads need no background threads.
class Loader final {
public:
    explicit Loader(unsigned workers = 4);
    LibraryPtr open(const std::filesystem::path& input, LibraryPtr previous = {}, std::stop_token stop = {});
    // Source recipes only. Use a private, trusted directory outside the
    // asset tree. Never use downloaded caches. Every source is still read
    // and hashed. The file is a conversion hint, not a deployment pack.
    LibraryPtr openCached(const std::filesystem::path& input, const std::filesystem::path& directory,
                          std::stop_token stop = {});
    // Add a project-relative glTF or GLB to an existing recipe. Keep
    // settings and IDs and publish a new, fully checked sibling recipe.
    // The existing recipe, source files and authored scene stay untouched.
    LibraryPtr addSource(const std::filesystem::path& recipe, const std::filesystem::path& relativeModel,
                         const std::filesystem::path& newRecipe, const SourceSelection& selection = {},
                         LibraryPtr previous = {}, std::stop_token stop = {});
    // The target is a new directory within a private staging area.
    // Its basename is the future mount below the recipe's directory.
    // The caller owns the prepared files on success. Publish the entire
    // directory first and then replace the recipe under a writer guard.
    StagedSource stageSource(const std::filesystem::path& recipe, LibraryPtr current,
                             const std::filesystem::path& external, const std::filesystem::path& target,
                             const SourceSelection& selection = {}, std::stop_token stop = {});
    // Repeat exact file checks after a person reviews an addition. Run
    // this outside the scene lock, under the cooperating project lease.
    void verifyAddition(const std::filesystem::path& recipe, LibraryPtr current, LibraryPtr proposed,
                        const std::filesystem::path& target, std::stop_token stop = {});
    // Rebuild only the hierarchy and default bindings from an accepted
    // glTF and recipe. No textures, external mesh buffers or chart baking.
    scene::Prefab readModel(const std::filesystem::path& recipe, const Library& accepted,
                            uint32_t index, std::stop_token stop = {});
private:
    friend struct detail::Builder;
    LibraryPtr openSource(const std::filesystem::path&, LibraryPtr previous, std::stop_token);
    LibraryPtr restoreSource(const std::filesystem::path&, const LibraryPtr&, detail::CacheIndex&, std::stop_token);
    LibraryPtr loadPack(const std::filesystem::path&, const LibraryPtr& previous, std::stop_token,
                        detail::CacheIndex* cache = nullptr);
    unsigned limit;
    std::unique_ptr<WorkBatch> team;
};

// A complete CPU revision. It owns no device, file handles or scene state.
// Concurrent readers share immutable mesh and pixel buffers. Opening an
// updated recipe can reuse individual buffers from the accepted revision.
class Library final {
public:
    // Input is an explicit .json recipe or a self-contained .cpack.
    static LibraryPtr open(const std::filesystem::path& input, LibraryPtr previous = {},
                           unsigned workers = 4, std::stop_token stop = {});
    // Stream to a new file, then publish without replacing an existing file.
    void saveNew(const std::filesystem::path& output) const;
    void saveNew(const std::filesystem::path& output, std::stop_token stop) const;

    // Populate an empty private cache from a newly created source
    // project. Never replace a file or seed a cache from a runtime pack.
    uint64_t saveCacheNew(const std::filesystem::path& recipe, const std::filesystem::path& directory,
                          std::stop_token stop = {}) const;

    const scene::AssetCatalog& catalog() const noexcept { return data->assets; }
    std::span<const Mesh> meshes() const noexcept { return data->shapes; }
    std::span<const Material> materials() const noexcept { return data->layers; }
    std::span<const ModelSource> models() const noexcept { return data->models; }
    std::span<const File> files() const noexcept { return data->sources; }
    std::span<const std::string> warnings() const noexcept { return data->messages; }
    uint32_t textureSize() const noexcept { return data->size; }
    float chartDensity() const noexcept { return data->density; }
    bool approximate() const noexcept { return data->approximate; }
    const Digest& digest() const noexcept { return data->fingerprint; }
    const LoadStats& stats() const noexcept { return metrics; }
    const Mesh* mesh(scene::AssetId id) const noexcept;
    const Material* material(scene::AssetId id) const noexcept;
    // Ordinals into catalog().entries(), ordered and unique. File zero
    // is the recipe. Every asset depends on it.
    std::span<const uint32_t> sourceUsers(uint32_t file) const;
    bool sameLayout(const Library& other) const noexcept;

private:
    friend struct detail::Builder;
    friend class Loader;
    friend class Character;
    Digest writePack(const std::filesystem::path&, std::stop_token) const;
    Library(scene::AssetCatalog catalog, detail::Builder&& builder);
    // Keep the measurements per open. Identical immutable packs can
    // share all of their content, including the dependency index.
    struct Data {
        Data(scene::AssetCatalog catalog, detail::Builder&& builder);
        scene::AssetCatalog assets;
        std::vector<Mesh> shapes;
        std::vector<Material> layers;
        std::vector<File> sources;
        std::vector<ModelSource> models;
        std::vector<std::string> messages;
        std::vector<uint32_t> offsets, consumers;
        uint32_t size;
        float density;
        bool approximate;
        Digest fingerprint, packHash;
        uint64_t packBytes;
    };
    LoadStats metrics;
    std::shared_ptr<const Data> data;
};

struct ImportOptions {
    uint32_t textureSize = 512;
    float chartDensity = 16;
    SourceSelection selection;
    bool approximate{}; // Explicit opt-in to reported material/attribute losses
    unsigned workers = 4;
};

// Build a fresh editable project. Only files actually used by selected
// resources enter the new directory. No source file or existing project
// is ever modified. The resulting Game.scene.json is independent of
// subsequent resource reloads.
LibraryPtr createProject(const std::filesystem::path& gltf, const std::filesystem::path& destination,
                         const ImportOptions& options = {}, std::stop_token stop = {});

} // namespace cosmic::content
