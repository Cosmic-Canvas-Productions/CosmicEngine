#pragma once

#include <Content/LevelAssets.hpp>
#include <Content/ModelInteraction.hpp>
#include <Content/ModelUpload.hpp>
#include <Content/CharacterScene.hpp>

namespace cosmic { class JobScheduler; }
namespace cosmic::content {

struct IndexedMotion {
    std::shared_ptr<const CharacterMotion> rig;
    std::vector<scene::AssetId> controllers;
    uint64_t solverBytes{};
    uint32_t slots{};
};

// CPU staging for one blocking graphics installation. Payload leases and
// contiguous upload arrays have separate budgets. Build on a worker, then
// bind at a frame boundary. Destroy the upload on a worker after success.
class LevelUpload final {
public:
    // The limit counts contiguous vertex/index, chart, packed skin and pixel data.
    // Mesh tables, instance metadata and GPU resources are not included.
    static uint64_t requiredBytes(const LevelAssets& selection,uint32_t characterSlots=0,
                                  const CharacterMotion* motion=nullptr,TexturePolicy textures={});
    LevelUpload(LevelAssetsPtr selection, uint64_t uploadLimit, std::stop_token cancel = {},
                const IndexedMotion* motion=nullptr,MotionView::Slots moving={},TexturePolicy textures={});
    LevelUpload(LevelUpload&&) noexcept = default;
    LevelUpload& operator=(LevelUpload&&) noexcept = default;
    cosmic::Geometry geometry() const &;
    cosmic::Geometry geometry() const && = delete;
    uint64_t uploadBytes() const noexcept { return bytes; }
    bool pending() const noexcept { return !consumed && (staging.model || actor); }
    // Optional derived data has its own cap. Omit it on tightly budgeted
    // machines. The original blocking renderer remains available.
    uint64_t prepareSurface(SurfacePlan plan, JobScheduler& jobs, uint64_t limit,
                            std::stop_token cancel = {});
    // Exercise the same binding and extraction as a graphics install
    // without starting Vulkan or mutating a live target.
    void checkScene(const scene::Session& scene) {
        publish(scene);
        scene::validateLightBudget(scene,target());
    }
private:
    friend class LevelView;
    ModelUpload staging;
    std::unique_ptr<CharacterScene> actor;
    std::vector<scene::AssetId> controllers;
    std::shared_ptr<const cards::PreparedSurface> surface;
    LevelAssetsPtr resources;
    uint64_t bytes{};
    bool consumed{};
    RenderScene& target() const noexcept { return actor ? actor->target() : *staging.bound.target; }
    cosmic::Geometry modelGeometry() const { return actor ? actor->geometry() : staging.geometry(); }
    void publish(const scene::Session& scene);
};

// The live binding remains usable after a failed upload or allocation limit.
// Device loss is terminal. Renderer, binding and scene share an owner thread.
class LevelView final {
public:
    // Call once with the renderer just created from initial.geometry().
    LevelView(Renderer& renderer, const scene::Session& scene, LevelUpload& initial);
    LevelView(const LevelView&)=delete;
    LevelView& operator=(const LevelView&)=delete;

    const LevelAssetsPtr& assets() const noexcept { return resources; }
    // Release the selection for a fixed GPU binding. Material lights
    // retain only geometry, including sections that may emit later.
    // assets() is then empty until another successful replace().
    void releasePayload() noexcept { resources.reset(); }
    // Queries for rigid meshes need the same geometry lease as publication.
    std::optional<NodeHit> interact(const NodeRay& query,const scene::Session& scene) const;
    RenderScene& target() const noexcept { return actor ? actor->target() : *live.target; }
    CharacterScene* character() const noexcept { return actor.get(); }
    std::span<const PointLight> lights() const noexcept;
    std::span<const ParticleSource> particles() const noexcept;
    ExtractionStats publish(const scene::Session& scene, WorkBatch* workers = nullptr);
    // On the graphics owner between frames. The caller retains the upload,
    // may cancel at any step and may still replace synchronously. Until
    // analysis joins, only immutable texture arrays may be inspected.
    GeometryProgress prepare(Renderer& renderer, const LevelUpload& incoming, uint64_t budget,
                             bool analysed = true) const;
    void cancel(Renderer& renderer) const noexcept;
    // Stages the candidate and then exchanges bindings without allocation.
    // On success incoming retains the retired binding and staging buffers
    // for deferred destruction, and must never be installed again.
    void replace(Renderer& renderer, const scene::Session& scene, LevelUpload& incoming);
private:
    LevelAssetsPtr resources;
    PublishedModel live;
    std::unique_ptr<CharacterScene> actor;
    std::shared_ptr<const scene::AssetCatalog> catalog;
    void adopt(LevelUpload& upload, const scene::Session& scene) noexcept;
};
} // namespace cosmic::content
