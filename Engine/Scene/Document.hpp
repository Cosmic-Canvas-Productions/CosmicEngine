#pragma once

#include "TransformGraph.hpp"
#include "Body.hpp"
#include "AssetIds.hpp"

#include <glm/vec3.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <stop_token>
#include <utility>
#include <variant>

namespace cosmic::scene {

struct LevelLimits;
struct LevelCost;

struct ObjectReference {
    ObjectId id{}; // Zero means no target.
    bool operator==(const ObjectReference&) const = default;
};

using FieldValue = std::variant<bool,int32_t,float,glm::vec3,ObjectReference,std::string>;

struct ScriptField {
    AssetId script{};
    uint32_t id{}; // Stable within this script, independent of display name.
    FieldValue value;
    bool operator==(const ScriptField&) const = default;
};

// Authored overrides only. An absent field uses its C# initializer. A
// validated block can be shared by the edit world and immutable history.
class ScriptFields {
public:
    static constexpr size_t maxPerScript = 64, maxPerObject = 256, maxTextBytes = 1024;
    ScriptFields() = default;
    explicit ScriptFields(std::vector<ScriptField> fields);
    bool empty() const noexcept { return !block; }
    std::span<const ScriptField> all() const noexcept {
        return block ? std::span<const ScriptField>(*block) : std::span<const ScriptField>{};
    }
    std::span<const ScriptField> forScript(AssetId script) const noexcept;
    bool operator==(const ScriptFields& other) const;
    size_t storageBytes() const noexcept;
    void validateAttachments(std::span<const AssetId> scripts) const;
    void validateReferences(const TransformGraph& graph) const;

    // Resolve each nonzero target in field order. A result of zero
    // clears the reference. The caller validates the receiving scene.
    // Only the ID can change. Sorting, field limits and value types
    // remain valid. Share the original block until a target changes.
    ScriptFields mapReferences(auto&& resolve) const {
        ScriptFields result=*this;
        if (!result.block) return result;
        const auto& values=*result.block;
        std::shared_ptr<std::vector<ScriptField>> changed;
        for (size_t i=0;i<values.size();++i) {
            const auto* ref=std::get_if<ObjectReference>(&values[i].value);
            if (!ref || !ref->id) continue;
            const ObjectId target=resolve(ref->id);
            if (target==ref->id) continue;
            if (!changed) changed=std::make_shared<std::vector<ScriptField>>(values);
            std::get<ObjectReference>((*changed)[i].value).id=target;
        }
        if (changed) result.block=std::move(changed);
        return result;
    }

private:
    std::shared_ptr<const std::vector<ScriptField>> block;
};

struct Mesh {
    AssetId asset{};
    AssetIds materials; // Stable IDs in mesh-local primitive order.
    bool operator==(const Mesh&) const = default;
};

struct Camera {
    float verticalFovRadians = 1.04719755f;
    bool operator==(const Camera&) const = default;
};

struct PointLight {
    glm::vec3 intensity{1}; // Linear RGB, in candela.
    float range = 10;
    float radius = .05f;
    bool operator==(const PointLight&) const = default;
};

struct Object {
    Transform transform;
    std::string name;
    std::optional<Mesh> mesh;
    std::optional<Camera> camera;
    std::optional<PointLight> light;
    AssetIds scripts; // Component execution order on this object.
    ScriptFields scriptFields;
    BodyComponent body;

    // Logical bytes for an object including its referenced field, asset and body blocks.
    size_t storageBytes() const noexcept;
    static void validateName(std::string_view value);
    void validateComponents() const;
};

void validateScripts(std::span<const AssetId> scripts);

// The high water mark survives deletion, undo and saving. The document
// owns source data only. It never contains runtime handles or GPU slots.
struct Document {
    static constexpr size_t maxObjects = 262'144;
    ObjectId lastId{};
    std::vector<Object> objects;
    // Absence permits C# configuration. An explicit default block is
    // authoritative even if every numeric value matches the defaults.
    std::optional<PhysicsSettings> physics;

    std::unique_ptr<TransformGraph> compile(
        std::pmr::memory_resource* memory = std::pmr::get_default_resource(), uint32_t reserveSlots = 0) const;
    std::string encode() const;
    static Document decode(std::string_view json);
    static Document load(const std::filesystem::path& path);
    void saveNew(const std::filesystem::path& path) const;

private:
    // Both public load paths validate the hierarchy exactly once. A session
    // keeps its compiled graph and a plain document discards it.
    friend class Session;
    friend class SceneCopy;
    friend class SceneLoad;
    friend class LevelLoad;
    // Only the owning session and its complete immutable copy already
    // have a validated hierarchy. Mutable documents must use encode().
    std::string encodeValidated() const;
    static Document parseLevel(std::string_view json,const LevelLimits& limits,
                               LevelCost& usage,std::stop_token cancel);
    static Document parseBytes(std::string_view json);
    static Document parseFile(const std::filesystem::path& path);
};

} // namespace cosmic::scene
