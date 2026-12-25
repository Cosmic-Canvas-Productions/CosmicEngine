#pragma once

#include "Document.hpp"

#include <array>
#include <cstddef>
#include <string_view>

namespace cosmic::scene {

// UUID bytes in network order. The project scopes script and asset IDs.
// The prefab retains its own identity when its label or file name changes.
struct PrefabInfo {
    using Id = std::array<std::byte,16>;
    Id project{}, id{};
    std::string name;
    static Id parseId(std::string_view hex);
    void validate() const;
    bool operator==(const PrefabInfo&) const = default;
};

// A detached, immutable branch. IDs 1..N are local, parents precede
// children and the root keeps its local matrix. Each distinct external
// script target becomes one required input, with local ID N+1+i. Names
// are hints for people. They never select a target in the new scene.
class Prefab final {
public:
    Prefab(const Prefab&) = default;
    Prefab(Prefab&&) noexcept = default;
    Prefab& operator=(const Prefab&) = delete;
    Prefab& operator=(Prefab&&) = delete;
    static constexpr size_t maxBytes = 64*1024*1024;
    static constexpr size_t maxNameBytes = 256;
    const PrefabInfo& info() const noexcept { return identity; }
    std::span<const Object> objects() const noexcept { return branch; }
    std::span<const std::string> inputs() const noexcept { return labels; }
    // Logical retained bytes, including owned capacities and shared
    // payloads charged in full. Excludes allocator bookkeeping.
    size_t storageBytes() const noexcept;
    std::string encode() const;
    // Combine a dense transform forest from the model importer under
    // one identity root. Mesh instances and local lights are supported.
    // A selected environment can be the only authored component. Its
    // scene-level assignment belongs to the source catalog, not the tree.
    static Prefab fromModel(PrefabInfo info, Document model, AssetId imageLight=0);
    static Prefab decode(std::string_view bytes);
    static Prefab load(const std::filesystem::path& path);
    void saveNew(const std::filesystem::path& path) const;

private:
    friend class Session;
    Prefab(PrefabInfo info, std::vector<Object> rows, std::vector<std::string> names);
    PrefabInfo identity;
    std::vector<Object> branch;
    std::vector<std::string> labels;
};

// Every handle must belong to the receiving edit world. Only an empty
// parent is optional. Inputs and root labels are borrowed for this call.
struct PrefabPlacement {
    Entity parent{};
    std::span<const Entity> inputs;
    std::optional<glm::mat4> local;
    std::optional<std::string_view> rootName;
};

} // namespace cosmic::scene
