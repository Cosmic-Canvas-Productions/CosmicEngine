#pragma once

#include "Library.hpp"

#include <Core/Paths.hpp>
#include <Core/WorkBatch.hpp>
#include <Scene/Json.h>
#include <blake3.h>
#include <cgltf.h>

#include <atomic>
#include <bit>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <unordered_map>
#include <variant>

namespace cosmic::content::detail {
namespace fs = std::filesystem;
using scene::AssetId;
using scene::json::require;
using Bytes = std::span<const uint8_t>;
using Blob = std::shared_ptr<const std::string>;

inline Bytes bytes(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()),text.size()};
}

constexpr uint64_t MiB = 1u<<20;
constexpr uint64_t maxRecipe = 8*MiB, maxSource = 1024*MiB, maxImage = 128*MiB;
constexpr uint64_t maxInput = 8*1024*MiB, maxCooked = 2*1024*MiB;
constexpr uint64_t maxCharts = 512*MiB;
constexpr uint32_t maxFiles = 16'384, maxMeshes = 65'536, maxMaterials = 2048;
constexpr uint32_t maxMessages = 4096;
constexpr uint32_t maxSections = 65'536;
constexpr uint32_t maxEdges = 8*MiB;
static_assert(std::endian::native == std::endian::little && sizeof(size_t) == 8);
static_assert(sizeof(Vertex) == 40 && sizeof(MeshRange) == 8);

inline void checkStop(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Content load cancelled");
}

// Length-prefix fields when combining variable-sized inputs. File hashes
// themselves are the standard unprefixed 256-bit BLAKE3.
class Hasher {
public:
    Hasher() { blake3_hasher_init(&state); }
    void raw(const void* data, size_t count) {
        if (count) blake3_hasher_update(&state,data,count);
    }
    template<class T> void scalar(const T& value) {
        static_assert(std::is_arithmetic_v<T>);
        raw(&value,sizeof(value));
    }
    void field(Bytes value) {
        scalar(uint64_t(value.size()));
        raw(value.data(),value.size());
    }
    void field(std::string_view value) { field(bytes(value)); }
    void field(const Digest& digest) { raw(digest.bytes.data(),digest.bytes.size()); }
    Digest finish() const {
        Digest digest;
        blake3_hasher_finalize(&state,digest.bytes.data(),digest.bytes.size());
        return digest;
    }
private:
    blake3_hasher state;
};

inline Digest hash(Bytes data) {
    Hasher h;
    h.raw(data.data(),data.size());
    return h.finish();
}

void validatePath(std::string_view relative);
bool regularEntry(const fs::path& path);
inline constexpr std::array<uint8_t,8> cacheHeader{'C','O','S','D','A','T','A',1};
// A private cache stores only the two model fields not available in
// the recipe. No names, identities or editable transforms live here.
struct CacheIndex {
    struct Placement { uint32_t file, objects; };
    std::vector<Placement> placements;
    uint64_t extraReads{}, extraHashOnly{}; // Mismatch before ordinary conversion.
};
uint64_t writeDerived(const Library& library, std::ostream& out, std::stop_token stop);
std::string localUri(std::string_view file, std::string_view uri);
Blob base64(std::string_view uri, bool image);
void validateOptions(uint32_t size, float density);
void checkSize(uint64_t& used, uint64_t bytes);

struct Selection {
    AssetId id{};
    std::string name;
    // null selects the implicit glTF material
    std::variant<std::monostate,uint32_t,std::string> select;
    std::vector<AssetId> materials;
    SurfaceProfile profile;
};
struct Source {
    std::string file;
    std::vector<Selection> meshes, materials;
    std::optional<ModelSource> model;
    bool localLights{}; // Explicit opt-in for scenes imported with punctual lighting.
};
struct Recipe {
    uint32_t size{};
    float density{};
    bool approximate{};
    std::vector<Source> sources;
    std::string encode() const;
    static Recipe decode(std::string_view json);
};

struct Builder {
    explicit Builder(std::stop_token cancel, Loader& context) : stop(cancel), loader(context) {}
    std::stop_token stop;
    Loader& loader;
    template<class F> void run(size_t count, F&& task) {
        if (count < 2 || loader.limit == 1) {
            for (size_t i = 0; i < count; ++i) task(i);
            return;
        }
        if (!loader.team) loader.team = std::make_unique<WorkBatch>(loader.limit);
        loader.team->run(count,std::forward<F>(task));
    }
    LibraryPtr previous;
    // Reuse immutable payloads across glTF documents in this one load.
    // Keys come from validated source streams and conversion parameters.
    // IDs, dependencies and material slots remain per asset.
    struct SharedData {
        std::map<std::array<uint8_t,32>,std::shared_ptr<const Geometry>> geometry;
        std::map<std::array<uint8_t,32>,std::shared_ptr<const Pixels>> pixels;
    };
    std::unique_ptr<SharedData> shared;
    std::vector<File> sources;
    std::vector<ModelSource> models;
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<std::string> warnings;
    LoadStats stats;
    Digest packHash;
    uint64_t packBytes{};
    uint32_t size{};
    float density{};
    uint64_t used{};
    bool approximate{};
    void loss(std::string message);
    LibraryPtr finish(scene::AssetCatalog catalog);
};
scene::AssetCatalog configure(Builder& output, const Recipe& recipe);

// Register dependency paths in deterministic order on the owner thread.
// Reads of registered files can overlap. Keep large source images only
// while a decoder needs them, including when several jobs share a file.
class Files {
public:
    Files(Builder& output, fs::path root, fs::path staging = {}, std::string mount = "Source/");
    uint32_t add(std::string_view relative, uint64_t limit);
    // Hash-only requests can return empty when the file has already
    // been hashed and its bytes are no longer resident.
    enum class Need { Bytes, Digest };
    Blob read(uint32_t index, Need need = Need::Bytes);
    uint64_t bytesRead() const noexcept { return readBytes.load(std::memory_order_relaxed); }
    uint64_t hashOnlyBytes() const noexcept { return probedBytes.load(std::memory_order_relaxed); }
    void verify(std::span<const File> sources) const;
private:
    struct Entry {
        std::mutex gate;
        fs::file_time_type modified;
        std::weak_ptr<const std::string> loading;
        bool read{};
    };
    fs::path resolve(std::string_view relative) const;
    Builder& builder;
    const fs::path root, staging;
    const std::string prefix;
    uint64_t total{};
    std::atomic_uint64_t readBytes{}, probedBytes{};
    std::mutex cacheGate;
    std::deque<Blob> recent;
    uint64_t retained{};
    std::vector<std::unique_ptr<Entry>> entries;
    std::unordered_map<std::string,uint32_t> byName;
};

// References into an active glTF document or a file registered before
// launching the pixel jobs. Only related images are loaded.
struct Image {
    enum class Storage { None, External, Embedded, Base64 } storage{};
    uint32_t file{};
    Bytes embedded;
    std::string_view uri;
    std::string_view mime;
};
struct Paint {
    std::array<float,4> color{1,1,1,1};
    float metallic = 1, roughness = 1, normalScale = 1, cutoff{};
    bool decal{};
    SurfaceProfile profile;
    Image base, surface, normal;
    bool textured() const noexcept {
        return base.storage != Image::Storage::None || surface.storage != Image::Storage::None ||
               normal.storage != Image::Storage::None;
    }
};
void bake(Builder& builder, Files& files, std::span<const Paint> paints, size_t first);

} // namespace cosmic::content::detail
