#pragma once

#include "Document.hpp"
#include <Assets/Mesh.hpp>

#include <optional>

namespace cosmic::scene {

// Meshes and materials are catalog entries. Other kinds identify their
// owning subsystem when explicitly transferring prefab references.
enum class AssetKind : uint32_t { Mesh = 1, Material = 2, Script = 3, Sound = 4, TransformTrack = 5 };

// A named finish overrides only the designated slots of a mesh. The
// original assignments are included so a switch between partial variants
// can restore missing slots, including in an indexed, source-free build.
struct MaterialChoice {
    uint32_t slot{};
    AssetId original{}, material{};
    bool operator==(const MaterialChoice&) const = default;
};

struct MaterialVariant {
    uint32_t index{}; // Ordinal in the source model, independent of display names.
    std::string name;
    std::vector<MaterialChoice> choices;
    bool operator==(const MaterialVariant&) const = default;
};

struct Asset {
    AssetKind kind{};
    AssetId id{};
    std::string name;
    std::string source; // Opaque provider key. Never interpreted as a file or executable path.
    uint32_t slots{}; // Number of material bindings, for meshes only.
    AssetId variantGroup{}; // First mesh ID of this source model.
    std::vector<MaterialVariant> variants;
    bool sameDeclaration(const Asset& other) const {
        return kind==other.kind && id==other.id && name==other.name &&
               source==other.source && slots==other.slots;
    }
    bool operator==(const Asset&) const = default;
};

// Local bounds for named procedural resources. Imported geometry gets
// its bounds from its library so its catalog has no duplicate copies.
struct MeshBounds {
    AssetId id{};
    Bounds box;
};

struct MeshSlot {
    std::string_view source;
    uint32_t slots{};
    std::optional<Bounds> bounds;
};

struct AssetBindings {
    std::vector<AssetId> meshes, materials;
};

// A catalog is an immutable mapping between authored IDs and a provider's
// named resources. The trusted script assembly supplies its own registry.
class AssetCatalog final {
public:
    static AssetCatalog fromEntries(std::vector<Asset> records, std::vector<MeshBounds> bounds = {});
    static AssetCatalog decode(std::string_view json);
    static AssetCatalog load(const std::filesystem::path& path);
    std::string encode() const;
    void saveNew(const std::filesystem::path& path) const;

    // Ordered by kind and then ID, independent of manifest order.
    std::span<const Asset> entries() const noexcept { return assets; }
    const Asset* find(AssetKind kind, AssetId id) const noexcept;
    const Bounds* bounds(AssetId mesh) const noexcept;
    void validate(const Mesh& mesh) const;
    void validateBindings(const Object& object) const;

    // Supply source keys in current provider order. Reject missing, extra
    // and duplicate resources and incompatible material layouts before
    // handing any slot array to the renderer.
    AssetBindings bind(std::span<const MeshSlot> meshes, std::span<const std::string_view> materials) const;

private:
    explicit AssetCatalog(std::vector<Asset> records);
    std::vector<Asset> assets;
    std::vector<uint32_t> bySource;
    std::vector<MeshBounds> boxes; // Same sorted order as the mesh prefix, or empty.
};

struct ReferencePage {
    uint32_t count{}, next{}; // Offset in document order. Zero when exhausted.
};

// Return each referring object once even if it uses an asset in many
// material slots. The caller supplies storage. No scene snapshots or
// per-object allocations are needed for a tool query.
ReferencePage assetUsers(const Document& scene, AssetKind kind, AssetId id, uint32_t offset,
                         std::span<ObjectId> output);

} // namespace cosmic::scene
