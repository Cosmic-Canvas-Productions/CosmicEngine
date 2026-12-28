#pragma once

#include "VertexChannels.hpp"
#include <Assets/Mesh.hpp>
#include <Assets/Material.hpp>
#include <Assets/Environment.hpp>
#include <Assets/TextureExpression.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <Core/WorkBatch.hpp>
#include <Scene/AssetCatalog.hpp>
#include <Scene/Prefab.hpp>

#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>

namespace cosmic::content {

// BLAKE3-256 of the bytes actually consumed. A digest identifies a
// revision of a resource. Its persistent asset ID survives that revision.
struct Digest {
    std::array<uint8_t,32> bytes{};
    bool operator==(const Digest&) const = default;
    static Digest compute(std::string_view bytes);
    static Digest readFile(const std::filesystem::path& path,uint64_t expectedBytes);
    std::string hex() const;
};

// Inspect numeric selector identities from bounded JSON in memory. This
// never opens an external URI or runs geometry or texture conversion.
void inspectBindings(std::span<const uint8_t> json,std::span<char> meshes,std::span<char> materials);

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
    std::vector<glm::vec4> colors; // Optional linear RGBA, aligned with the final vertices.
    // A zero tangent denotes a primitive with no authored frame.
    std::vector<glm::vec4> tangents;
    // Interleaved per vertex. Only the domains beyond Vertex::uv1.
    std::vector<glm::vec2> additionalUV;
    // The usual triangle-only case needs no parallel storage.
    std::vector<MeshTopology> topologies;
    VertexChannels channels;
    MeshTopology topology(size_t index) const {
        return topologies.empty() ? MeshTopology::Triangles : topologies.at(index);
    }
    uint64_t triangleCount() const {
        if (topologies.empty()) return indices.size()/3;
        uint64_t count{};
        for (size_t i=0;i<sections.size();++i)
            if (topology(i)==MeshTopology::Triangles) count+=sections[i].indexCount/3;
        return count;
    }
    size_t uvStride() const noexcept { return vertices.empty() ? 0 : additionalUV.size()/vertices.size(); }
    uint64_t bytes() const noexcept {
        return vertices.size()*sizeof(Vertex)+indices.size()*sizeof(uint32_t)+sections.size()*sizeof(MeshRange)+
               (colors.size()+tangents.size())*sizeof(glm::vec4)+additionalUV.size()*sizeof(glm::vec2)+
               topologies.size()*sizeof(MeshTopology)+channels.storage.size();
    }
};

// Extra controls for the standard renderer. Solid uses weight as its
// wettable fraction, textile as transmission and foliage as a multiplier
// on the thickness texture. Glass represents one parallel-sided pane.
// Emitter weight is the luminance of a white diffuser in cd/m². Unlit
// displays base color and vertex tint without adding radiance to the scene.
// Append only. These values are shared by packed profiles and Studio.
enum class SurfaceModel : uint32_t { Solid, Glass, Textile, Foliage, Emitter, Unlit, UnlitFront };
struct SurfaceProfile {
    SurfaceModel model{};
    float weight = 1;
    float ior = 1.52f;
    float opticalDepth{}; // absorption per metre times thickness in metres
    bool operator==(const SurfaceProfile&) const = default;
    bool unlit() const noexcept { return model==SurfaceModel::Unlit || model==SurfaceModel::UnlitFront; }
    glm::vec3 radiance(std::span<const uint8_t> srgb) const;
    bool valid(float cutoff, bool decal, bool blend=false) const noexcept {
        if (!validAlphaCutoff(cutoff)) return false;
        if (decal) return !blend && cutoff == 0 && *this == SurfaceProfile{};
        if (blend && cutoff != 0) return false;
        if (unlit()) return *this == SurfaceProfile{model};
        if (blend) return *this == SurfaceProfile{};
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

// One immutable payload can participate in otherwise unrelated materials.
// File provenance, filtering, transfer functions and UVs stay on the
// binding. Replacing an input can split or join this sharing next revision.
class EncodedImage {
    std::shared_ptr<const uint8_t> storage;
    size_t length{};
    Digest identity;
public:
    EncodedImage() = default;
    EncodedImage(std::shared_ptr<const std::string> value,Digest digest) noexcept
        : storage(value,value ? reinterpret_cast<const uint8_t*>(value->data()) : nullptr),
          length(value ? value->size() : 0),identity(digest) {}
    EncodedImage(std::shared_ptr<const uint8_t> value,size_t size,Digest digest) noexcept
        : storage(std::move(value)),length(storage ? size : 0),identity(digest) {}
    size_t size() const noexcept { return length; }
    bool empty() const noexcept { return size()==0; }
    const uint8_t* data() const noexcept { return storage.get(); }
    const uint8_t* begin() const noexcept { return data(); }
    const uint8_t* end() const noexcept { return storage ? data()+size() : nullptr; }
    const Digest& digest() const noexcept { return identity; }
    bool operator==(const EncodedImage& other) const noexcept {
        return size()==other.size() && (storage==other.storage ||
            (storage && other.storage && identity==other.identity && !std::memcmp(data(),other.data(),size())));
    }
};

// Resolution and aspect ratio are checked before allocating any texels.
struct NativeImage {
    uint32_t width{}, height{};
    EncodedImage encoded;
    bool operator==(const NativeImage&) const = default;
};

// Per-scene, prefiltered light. Keep the original encoded faces so
// editing, packing and streaming preserve every sample and supplied mip.
struct ImageLight {
    scene::AssetId id{};
    Environment::Header header;
    std::vector<NativeImage> faces; // mip-major, +X -X +Y -Y +Z -Z
    Digest digest;
    Digest identity() const;
    void validate(std::stop_token stop={}) const;
    void decode(std::vector<uint32_t>& rgba,std::stop_token stop={}) const;
};

struct NativeMaterial {
    // Standard map bindings come first, followed by expression leaves
    // in deterministic sampling order.
    std::vector<NativeImage> maps=std::vector<NativeImage>(materialMapCount);
    TextureExpressions expressions;
    MaterialFactors factors;
    bool operator==(const NativeMaterial&) const = default;
    // Earlier packs and Studio clients address at most 24 local UVs.
    // A variant can use the next slot even with no retroreflection or
    // transform table, when the transforms were baked into its mesh.
    bool requiresExtendedSlots() const noexcept {
        constexpr auto limit=uint32_t(MaterialMap::Retroreflection);
        if ((factors.physical.mask&MaterialOptics::retroreflectionBit) || factors.transforms.size()>limit)
            return true;
        for (auto sampler:factors.physical.samplers)
            if (sampler.coordinate()>=limit) return true;
        for (const auto& step:expressions.steps)
            if (step.sampling().coordinate()>=limit) return true; // Excludes direct vertex streams.
        return false;
    }
    // First slot backed by the same immutable allocation, or this slot
    // for an absent map. Independent files can diverge next revision.
    size_t owner(size_t index) const noexcept {
        const auto* data=maps[index].encoded.data();
        if (data) for (size_t i=0;i<index;++i)
            if (maps[i].encoded.data()==data) return i;
        return index;
    }
    // Footprint of this material in isolation. Libraries and streamed sets
    // additionally count payloads shared by distinct materials only once.
    uint64_t bytes() const noexcept {
        uint64_t size{};
        for (size_t i=0;i<maps.size();++i)
            if (owner(i)==i) size+=maps[i].encoded.size();
        return size;
    }
    bool present() const noexcept {
        if (factors!=MaterialFactors{} || !expressions.empty()) return true;
        for (const auto& map:maps) if (!map.encoded.empty()) return true;
        return false;
    }
};

struct Pixels {
    std::vector<uint8_t> color, surface;
    float cutoff{};
    bool decal{};
    SurfaceProfile profile;
    MaterialSampling sampling;
    glm::vec3 emission{}; // Linear RGB radiance, independent of surface reflectance.
    // Optional sRGB emission RGB and linear indirect visibility in alpha.
    std::vector<uint8_t> lighting;
    bool blend{}; // Straight glTF opacity. Older decal packs retain transmittance.
    // Independent specular-glossiness workflow. RGB here is the sRGB
    // specular reflectance. Color carries diffuse and surface.z roughness.
    // Only the shader can combine samples taken in different UV domains.
    std::vector<uint8_t> reflectance;
    NativeMaterial native;
    bool frontOnly{}; // Authored glTF winding, including transmissive sheets.
    // A thick boundary is always oriented. Keep the sheet preference
    // in the source and pack so it survives later thickness edits.
    bool renderFrontOnly() const noexcept {
        return frontOnly || (profile.model==SurfaceModel::Solid && native.factors.physical.surface[2]>0);
    }
    bool extended() const noexcept {
        return frontOnly || native.present() || blend || !lighting.empty() || !reflectance.empty() ||
               emission!=glm::vec3(0) || sampling!=MaterialSampling{};
    }
    bool valid() const noexcept {
        return profile.valid(cutoff,decal,blend) && sampling.valid() && native.factors.valid() &&
               native.expressions.valid() && native.maps.size()==materialMapCount+native.expressions.images() &&
               (!profile.unlit() || (emission==glm::vec3(0) && lighting.empty() && reflectance.empty())) &&
               glm::all(glm::greaterThanEqual(emission,glm::vec3(0))) &&
               glm::all(glm::lessThanEqual(emission,glm::vec3(65504)));
    }
    bool validImages(size_t length) const noexcept {
        return color.size()==length && surface.size()==length &&
               (lighting.empty() || lighting.size()==length) &&
               (reflectance.empty() || (!decal && reflectance.size()==length));
    }
    uint64_t workingBytes() const noexcept { return color.size()+surface.size()+lighting.size()+reflectance.size(); }
    uint64_t bytes() const noexcept { return workingBytes()+native.bytes(); }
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
    uint64_t chartTests{}; // Validated work at this mesh's local chart density
    std::shared_ptr<const SurfaceAtlas> charts; // Mesh-local. Empty at density zero.
    Bounds bounds{}; // Local extent of indexed vertices only
    Storage storage;
    float chartDensity{}; // Local texels per unit after accounting for the source hierarchy.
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
    // Working arrays and immutable encoded inputs have different lifetimes.
    // The full-resolution images can be paged without committing this amount
    // of heap memory. Keep the allocation guard for geometry and conversions.
    static constexpr uint64_t workingCapacity=2ull<<30, imageCapacity=8ull<<30;
    // Selection records include stable IDs, names and, for ambiguous
    // declarations, binding evidence used when reimporting a large model.
    static constexpr uint64_t recipeCapacity=64ull<<20;
    static constexpr uint64_t resourceCapacity=workingCapacity+imageCapacity, chartCapacity=512ull<<20;
    uint64_t bytesRead{};
    uint64_t hashOnlyBytes{}; // Subset of source reads made with one chunk of scratch
    uint32_t meshesReused{}, materialsReused{}, imagesDecoded{};
    uint32_t chartsBaked{};
    uint64_t chartBytes{}, cookedBytes{}; // Unique charts, then logical total including every binding
    uint64_t chartScratchPeak{}; // Peak simultaneous temporary projection bytes during this load
    uint64_t imageScratchPeak{}; // Peak live allocations inside the image codecs
    uint64_t payloadBytes{}; // Unique geometry, chart and pixel data, excluding metadata and capacity
    uint64_t resourceBytes{}; // Unique geometry, working layers and encoded images. Charts separate.
    uint32_t geometryStreams{}, pixelStreams{};
    bool packed{};
    CacheStats cache;
};

class Library;
class CharacterMotion;
using LibraryPtr = std::shared_ptr<const Library>;
namespace detail { struct Builder; struct CacheIndex; }

// Editor-only placement information. Runtime packs contain the cooked
// resources. They need no editable model tree or glTF parser at playback.
struct ModelSource {
    scene::PrefabInfo info;
    std::optional<uint32_t> sceneIndex;
    uint32_t file{}, meshes{}, materials{}, objects{}; // Includes the group root
    scene::AssetId imageLight{}; // Resolved from the selected scene, stable across source revisions.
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
    static constexpr uint64_t defaultMotionLimit=256ull<<20;
    explicit Loader(unsigned workers = 4, uint64_t motionLimitBytes=defaultMotionLimit);
    LibraryPtr open(const std::filesystem::path& input, LibraryPtr previous = {}, std::stop_token stop = {});
    // Source recipes only. Use a private, trusted directory outside the
    // asset tree. Never use downloaded caches. Every source is still read
    // and hashed. The file is a conversion hint, not a deployment pack.
    LibraryPtr openCached(const std::filesystem::path& input, const std::filesystem::path& directory,
                          std::stop_token stop = {});
    // Reuse a trusted conversion only after an exact source match. A local
    // player must not publish, repair or replace the editor's cache.
    LibraryPtr openCachedReadOnly(const std::filesystem::path& input, const std::filesystem::path& directory,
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
    // glTF and recipe. Only external buffers containing instance placement
    // data are read. No texture decoding, mesh conversion or chart baking.
    scene::Prefab readModel(const std::filesystem::path& recipe, const Library& accepted,
                            uint32_t index, std::stop_token stop = {});
private:
    friend struct detail::Builder;
    LibraryPtr openCache(const std::filesystem::path&, const std::filesystem::path&, std::stop_token, bool writable);
    LibraryPtr openSource(const std::filesystem::path&, LibraryPtr previous, std::stop_token);
    LibraryPtr restoreSource(const std::filesystem::path&, const LibraryPtr&, detail::CacheIndex&, std::stop_token);
    LibraryPtr loadPack(const std::filesystem::path&, const LibraryPtr& previous, std::stop_token,
                        detail::CacheIndex* cache = nullptr);
    unsigned limit;
    uint64_t motionBudget;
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
    // Editable sources can include any number of animated models. Runtime
    // packs keep motion in a separately verified file bound to this library.
    const std::shared_ptr<const CharacterMotion>& motion() const noexcept { return data->motion; }
    std::span<const ModelSource> models() const noexcept { return data->models; }
    std::span<const ImageLight> imageLights() const noexcept { return data->imageLights; }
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
        std::vector<ImageLight> imageLights;
        std::shared_ptr<const CharacterMotion> motion;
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
    // Requested square working layers. Native maps retain their own
    // resolution and aspect ratio independently of this setting.
    static constexpr uint32_t maximumTextureSize=8192;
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
