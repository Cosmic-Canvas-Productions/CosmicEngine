#pragma once

#include "TransformGraph.hpp"
#include "Body.hpp"
#include "MeshMotion.hpp"
#include "Particles.hpp"
#include "AssetIds.hpp"
#include "InstanceAttributes.hpp"

#include <Core/Projection.hpp>
#include <Core/NodeFlags.hpp>
#include <Core/LightBudget.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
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
    MotionComponent motion{};
    InstanceAttributes attributes{};
    bool operator==(const Mesh&) const = default;
};

// Automatic preserves legacy document-order selection. Explicit primary
// candidates compete by priority then stable ID. Overlays composite in
// ascending priority order. Disabled cameras can still be previewed.
enum class CameraOutput : uint32_t { Automatic, Primary, Overlay, Disabled };

struct Camera {
    float verticalFovRadians = 1.04719755f;
    CameraProjection projection{};
    CameraOutput output{};
    uint32_t priority{};
    glm::vec4 viewport{0,0,1,1}; // Top-left origin and size, normalized to the final display.
    void validate() const;
    bool operator==(const Camera&) const = default;
};

struct PointLight {
    glm::vec3 intensity{1}; // Linear RGB, in candela.
    float range = 10;
    float radius = .05f;
    // A nonzero outer half angle aims the light along local -Z.
    double innerRadians{}, outerRadians{};
    bool moving{};
    // Directional RGB illuminance (lux) arrives along local -Z.
    // Translation, radius and range do not affect a parallel beam.
    bool directional{};
    LightEmission emission{};
    AssetId projectionMaterial{}; // Optional spot image, addressed like other materials.
    bool operator==(const PointLight&) const = default;
};

// The animation table may move when a model is combined with another
// source. Address each attachment relative to its mesh or its independent
// transform controller. A controller itself has no geometry or offset.
struct ActorNode {
    enum class Kind : uint8_t { Mesh, Track, Controller };
    AssetId asset{};
    int32_t offset{};
    glm::mat4 rest{1};
    Kind kind{};
    bool controller() const noexcept { return kind==Kind::Controller; }
    bool operator==(const ActorNode&) const = default;
};

class ActorMount {
    std::shared_ptr<const ActorNode> node;
public:
    ActorMount()=default;
    explicit ActorMount(const ActorNode& value);
    explicit operator bool() const noexcept { return bool(node); }
    const ActorNode* operator->() const noexcept { return node.get(); }
    const ActorNode& operator*() const { return *node; }
    bool operator==(const ActorMount& other) const {
        return node==other.node || (node && other.node && *node==*other.node);
    }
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
    ParticleComponent particles;
    ActorMount mount;
    // Local authored state. Keep inherited values and temporary gameplay
    // visibility out of the document so reparenting can restore defaults.
    static constexpr uint8_t hidden=nodeState::hidden, unselectable=nodeState::unselectable, unhoverable=nodeState::unhoverable;
    static constexpr uint8_t independentVisibility=nodeState::independentVisibility;
    uint8_t nodeFlags{};

    // Logical bytes for an object including its referenced field, asset and body blocks.
    size_t storageBytes() const noexcept;
    static void validateName(std::string_view value);
    void validateComponents() const;
};

void validateScripts(std::span<const AssetId> scripts);

// Scene-wide daylight and physical camera response. Keep defaults in the
// document layer so a headless edit and a legacy game use the same light.
enum class DisplayCurve : uint32_t { ACES, AgX, Filmic, Neutral };
enum class SkyModel : uint32_t { Panorama, Atmosphere, ImageBased };
enum class MeterMode : uint32_t { Manual, Automatic };
struct EnvironmentSettings {
    glm::vec3 sunDirection{-.81f,.94f,.32f}; // Toward the sun, Y up.
    glm::vec3 sunColor{1.28f,.96f,.63f};     // Linear Rec.709 tints.
    glm::vec3 skyTint{.53f,.78f,1.54f};
    float sunLux=2400, skyLux=1020;
    float sunRadius=.00465f, skyRotation=0; // Radians.
    float emissionScale=1, ev100=9;
    float whiteBalance=6504, tint=0;
    float bloom=.032f, bloomAngle=.35f;     // Intensity and half-energy angle in degrees.
    float vignette=.32f, sharpness=.32f;
    DisplayCurve toneMap=DisplayCurve::ACES;
    SkyModel skyModel=SkyModel::Panorama;
    float sourceLux=130000, aerosol=1, ozone=300; // Before atmospheric losses, relative haze and Dobson units.
    float cloudCoverage=0, cloudBase=1400, cloudDepth=1700, cloudDensity=.024f;
    float windX=0, windZ=0; // Meters per second of simulation time.
    float fogDensity=0, fogBase=0, fogFalloff=.1f, fogRadius=36, fogAnisotropy=.48f;
    glm::vec3 fogColor{.95f,.965f,.98f}, fogCenter{};
    float wetness=0, pooling=0;
    MeterMode metering=MeterMode::Manual;
    float compensation=0, minEV=1, maxEV=16, speedUp=3, speedDown=1.5f, localExposure=0;
    float focusDistance=5, apertureRadius=0, shutter=0; // Meters, meters and fraction of a frame.
    // Zero selects the camera-aware default. Asset IDs address immutable
    // files in the project's Assets directory, zero selects the built-in.
    float shadowDistance=0;
    AssetId panorama{},framePass{};
    float indirectDistance=0,cloudShadowDistance=0,rayDistance=0;
    uint32_t textureMiB{},textureUploadKiB{},residentTextureSide{};
    bool extended() const noexcept {
        return shadowDistance || panorama || framePass || indirectDistance || cloudShadowDistance ||
            rayDistance || textureMiB || textureUploadKiB || residentTextureSide || fogRadius>150;
    }
    static EnvironmentSettings imageBased(AssetId light);
    bool operator==(const EnvironmentSettings&) const = default;
    void validate() const;
};

// The high water mark survives deletion, undo and saving. The document
// owns source data only. It never contains runtime handles or GPU slots.
struct Document {
    static constexpr size_t maxObjects = 262'144;
    ObjectId lastId{};
    std::vector<Object> objects;
    // Absence permits C# configuration. An explicit default block is
    // authoritative even if every numeric value matches the defaults.
    std::optional<PhysicsSettings> physics;
    std::optional<EnvironmentSettings> environment;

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
