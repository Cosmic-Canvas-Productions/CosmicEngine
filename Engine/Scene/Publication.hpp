#pragma once

#include "Session.hpp"
#include <Core/LightBudget.hpp>
#include <Core/Particles.hpp>
#include <Renderer/RenderScene.hpp>

namespace cosmic::scene {

// One publication owns the extracted set of a render scene. Supply the
// asset IDs in the current model's mesh and material slot order. For shared
// geometry, provide a compact mesh slot for each ID in first-use order.
// Renderer indices are never written back to the authored document.
class Publication final {
public:
    // Object-specific copies of a mesh allow independent deformation.
    // The persistent mesh ID and material bindings stay unchanged.
    struct MeshOverride { ObjectId object; AssetId asset; uint32_t slot; uint32_t pose=UINT32_MAX; };
    struct MotionSlot { AssetId mesh; uint32_t slot; };
    struct MotionOwner { uint32_t object, motion; };
    Publication(std::span<const AssetId> meshes, std::span<const AssetId> materials,
                std::span<const uint32_t> meshSlots = {},std::span<const MeshOverride> instances = {},
                std::span<const MotionSlot> motions = {},std::span<const uint32_t> posedMaterials = {});
    // Construct all provider bindings before changing the project. Assign
    // the returned owner directly to replace a previous publication. A
    // failed reload preserves both the old bindings and the scene history.
    static std::unique_ptr<Publication> bind(Session& session, Revision expected, AssetCatalog catalog,
                                             std::span<const MeshSlot> meshes,
                                             std::span<const std::string_view> materials);
    Publication(const Publication&) = delete;
    Publication& operator=(const Publication&) = delete;

    ExtractionStats publish(const Session& source, RenderScene& destination, WorkBatch* workers = nullptr);
    std::span<const cosmic::PointLight> lights() const noexcept {
        return cache.filtered ? cache.filteredLights : cache.lights;
    }
    // Interaction is independent of rendering. Use the same restrictions
    // before comparing geometry distances for both picking operations.
    uint8_t nodeFlags(ObjectId object) const;
    bool matches(const Session& source,const RenderScene& target) const {
        return cache.scene==target.id() && cache.rendered==target.instanceRevision() &&
               cache.generation==source.world().generation() && cache.revision==source.world().revision() &&
               cache.components==source.componentRevision() && cache.visibility==source.visibilityRevision();
    }
    std::span<const ParticleSource> particles() const noexcept { return cache.particles; }
    // Rigid actor instances share their deformation and insert the
    // sampled node between the object transform and instance transform.
    std::span<const ObjectId> instanceNodes() const noexcept { return cache.nodes; }
    struct Properties {
        float verticalFovRadians{};
        CameraProjection projection{};
        glm::vec3 intensity{};
        float range{},radius{};
        double inner{},outer{};
        bool directional{};
        LightEmission emission{};
        uint8_t nodeFlags{};
        bool operator==(const Properties&) const = default;
        void apply(cosmic::PointLight& lamp) const {
            lamp.intensity=intensity;
            lamp.range=range;
            lamp.sourceRadius=radius;
            lamp.directional=directional;
            lamp.spot.inner=inner;
            lamp.spot.outer=outer;
            lamp.emission=emission;
        }
    };
    bool sampleInstances(RenderScene& destination,std::span<const glm::mat4> models,
                         std::span<const Properties> settings={},std::span<const uint8_t> nodeStates={});
    const glm::mat4& sampledNode(ObjectId object) const;
    // The animation and gameplay threads do not retain the scene graph.
    // Copy the transform and evaluate each lamp or camera from the
    // current controller after its pose is sampled.
    struct Mount {
        ObjectId object,owner;
        ActorMount binding;
        uint32_t slot,light=UINT32_MAX;
        bool camera{};
        Properties rest{},sample{};
        glm::mat4 base{1},node{1};
        glm::mat4 world() const { return base*node; }
    };
    std::span<const Mount> mounts() const noexcept { return cache.mounts; }
    const Mount* mount(ObjectId object) const;
    // Same order as lights(). Slots refer to the last published world.
    std::span<const uint32_t> lightSlots() const noexcept {
        return cache.filtered ? cache.filteredSlots : cache.lightsAt;
    }
    // Pairs of graph slot and index in the motion reservation table.
    std::span<const MotionOwner> motionOwners() const noexcept { return cache.moving; }

private:
    struct Asset { AssetId id; uint32_t slot; };
    struct Placed {
        uint32_t packet;
        glm::mat4 parent, node{1};
        InstancePose placement;
        glm::mat4 world() const { return parent*placement.transform(node); }
    };
    struct Cache {
        uint64_t generation{}, revision{}, visibility{}, components{}, scene{}, rendered{};
        std::vector<uint32_t> slots, materials, authoredLights, lightsAt;
        std::vector<InstanceInput> inputs;
        std::vector<Placed> placed;
        std::vector<Mount> mounts;
        std::vector<ObjectId> nodes;
        std::vector<uint32_t> changed;
        std::vector<MotionOwner> moving;
        std::vector<cosmic::PointLight> lights;
        std::vector<uint32_t> particleSlots;
        std::vector<ParticleSource> particles;
        // Inputs are in persistent object order. Keep the scene switch,
        // gameplay visibility and animated switches independent. Bit 3 is
        // reserved for an object parked or hidden by the game itself.
        struct Switches {
            uint8_t authored{},animated{};
            bool visible() const { return !((authored|animated)&(Object::hidden|8)); }
        };
        std::vector<uint8_t> inherited;
        std::vector<Switches> switches;
        std::vector<uint32_t> actorPackets;
        bool hidden(uint32_t slot) const { return !inherited.empty() && (inherited[slot]&Object::hidden); }
        std::vector<uint32_t> filteredSlots;
        std::vector<cosmic::PointLight> filteredLights;
        bool filtered{};
        void filterLights();
    };
    std::vector<Asset> meshes, materials;
    std::vector<MeshOverride> instances;
    std::vector<MotionSlot> motions;
    std::vector<uint32_t> posed;
    std::shared_ptr<const AssetCatalog> library;
    Cache cache;

    static std::vector<Asset> index(std::span<const AssetId> ids, std::span<const uint32_t> slots = {});
    static uint32_t resolve(const std::vector<Asset>& index, AssetId id);
    Cache prepare(const Session& source) const;
};

// Check the renderer's combined budget on a CPU-only publication. Each
// emitting material on an instance can become a separate mesh light.
LightBudget measureLightBudget(const Session& source,RenderScene& published);
inline void validateLightBudget(const Session& source,RenderScene& published) {
    measureLightBudget(source,published).validate();
}

// Camera local axes are -Z forward and +Y up, including inherited roll.
void positionCamera(CameraPose& pose, const glm::mat4& world);
CameraPose cameraPose(const Session& session, Entity entity);

// A spotlight uses the same forward axis as a camera. Range and source
// radius are physical distances, independent of inherited object scale.
void positionLight(cosmic::PointLight& light, const glm::mat4& world);

struct PickTicket {
    Revision revision;
    uint64_t request{}, scene{}, geometry{};
    ViewportHandle viewport{};
};

// Keep only the latest ticket for each selection tool. A delayed hit has
// to match its authoring revision, library, viewport and live instance.
std::optional<Entity> resolvePick(const Session& session, const RenderScene& target,
                                  const PickTicket& ticket, const PickResult& result);

} // namespace cosmic::scene
