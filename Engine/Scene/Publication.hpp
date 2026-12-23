#pragma once

#include "Session.hpp"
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
    struct MeshOverride { ObjectId object; AssetId asset; uint32_t slot; };
    Publication(std::span<const AssetId> meshes, std::span<const AssetId> materials,
                std::span<const uint32_t> meshSlots = {},std::span<const MeshOverride> instances = {});
    // Construct all provider bindings before changing the project. Assign
    // the returned owner directly to replace a previous publication. A
    // failed reload preserves both the old bindings and the scene history.
    static std::unique_ptr<Publication> bind(Session& session, Revision expected, AssetCatalog catalog,
                                             std::span<const MeshSlot> meshes,
                                             std::span<const std::string_view> materials);
    Publication(const Publication&) = delete;
    Publication& operator=(const Publication&) = delete;

    ExtractionStats publish(const Session& source, RenderScene& destination, WorkBatch* workers = nullptr);
    std::span<const cosmic::PointLight> lights() const noexcept { return cache.lights; }
    // Same order as lights(). Slots refer to the last published world.
    std::span<const uint32_t> lightSlots() const noexcept { return cache.lightsAt; }

private:
    struct Asset { AssetId id; uint32_t slot; };
    struct Cache {
        uint64_t generation{}, revision{}, visibility{}, components{}, scene{}, rendered{};
        std::vector<uint32_t> slots, materials, authoredLights, lightsAt;
        std::vector<InstanceInput> inputs;
        std::vector<cosmic::PointLight> lights;
    };
    std::vector<Asset> meshes, materials;
    std::vector<MeshOverride> instances;
    std::shared_ptr<const AssetCatalog> library;
    Cache cache;

    static std::vector<Asset> index(std::span<const AssetId> ids, std::span<const uint32_t> slots = {});
    static uint32_t resolve(const std::vector<Asset>& index, AssetId id);
    Cache prepare(const Session& source) const;
};

// Camera local axes are -Z forward and +Y up, including inherited roll.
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
