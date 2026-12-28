#pragma once

#include <Content/CharacterView.hpp>
#include <Content/CharacterFrame.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::content {

// Each attached controller owns an independent deformation slot. Meshes
// without a controller share one rest slot. Slots can be reserved for a
// group of levels and reused in persistent object order at each crossing.
class CharacterScene final {
public:
    CharacterScene(const Character& asset,const scene::Session& initial,
                   std::span<const scene::AssetId> controllers,uint32_t reserve=0,
                   CharacterBudget limits={},std::stop_token cancel={},MotionView::Slots plan={});
    // Prepare GPU input outside the project lock. The first publication
    // must supply the controller list and current scene.
    CharacterScene(const Character& asset,uint32_t reserve,CharacterBudget limits,std::stop_token cancel={},
                   MotionView::Slots plan={});
    CharacterScene(const CharacterMotion& motion,const LevelAssets& selection,uint32_t reserve,
                   CharacterBudget limits,std::stop_token cancel={},MotionView::Slots plan={});
    CharacterScene(const Character& source,const SceneAssets& selection,uint32_t reserve,
                   CharacterBudget limits,std::stop_token cancel={},MotionView::Slots plan={});
    CharacterScene(const CharacterScene&)=delete;
    CharacterScene& operator=(const CharacterScene&)=delete;
    // The controller type list must be sorted, unique and nonzero.
    // The minimum includes an unanimated slot only when needed.
    static uint32_t requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> controllers,
                                  std::span<const CharacterPart> parts={},std::span<const CharacterTrack> tracks={});

    cosmic::Geometry geometry() const & { return view->geometry(); }
    cosmic::Geometry geometry() const && = delete;
    void releaseUpload() noexcept { view->releaseUpload(); }
    uint64_t uploadBytes() const noexcept { return view->uploadBytes(); }
    RenderScene& target() noexcept { return view->target(); }
    uint32_t slots() const noexcept { return view->slots(); }
    uint32_t controllers() const noexcept { return uint32_t(owners.size()); }
    // Rigid streams precede actor slots in a character upload. A logical
    // library ID cannot be inferred from a renderer slot in that order.
    scene::AssetId sourceMesh(uint32_t slot) const noexcept {
        for (size_t i=0;i<meshSlots.size();++i) if (meshSlots[i]==slot) return meshes[i];
        return 0;
    }
    const scene::Publication& bindings() const;
    std::span<const PointLight> lights() const { return bindings().lights(); }
    std::span<const ParticleSource> particles() const { return bindings().particles(); }
    // Rebuild object bindings only when the scene or component layout changes.
    ExtractionStats publish(const scene::Session& scene,WorkBatch* workers=nullptr);
    ExtractionStats publishWithControllers(const scene::Session& scene,std::span<const scene::AssetId> controllers,
                                           WorkBatch* workers=nullptr,scene::ObjectId previewObject=0);
    // Tooling can audition a single actor before any scripts are attached.
    // Its deformation slot is separate from other actors at rest.
    static uint32_t previewSlots(const scene::Document& scene,scene::ObjectId actor,std::span<const CharacterPart> parts={},std::span<const CharacterTrack> tracks={});
    // One row per attached controller in persistent owner order.
    bool sample(std::span<const CharacterFrame> frames,uint32_t hertz,WorkBatch* workers=nullptr);
private:
    void bindMotion(const CharacterMotion& motion,std::span<const Mesh> shapes,std::span<const Material> surfaces);
    void bindSlots(std::span<const Mesh> shapes,std::span<const Material> surfaces);
    std::vector<scene::AssetId> meshes, materials, types;
    std::vector<uint32_t> meshSlots,sourceStarts;
    std::vector<CharacterTrack> tracks;
    std::vector<CharacterPart> allParts; // Only when selected geometry omits a source mesh.
    std::vector<uint8_t> restStates;
    std::vector<Character::Controller> owners;
    std::vector<CharacterPose> requests;
    struct NodePlacement { uint32_t controller, node; };
    std::vector<NodePlacement> placed;
    std::vector<NodePlacement> flagged;
    std::vector<uint8_t> states;
    std::vector<glm::mat4> nodeTransforms;
    std::vector<scene::Publication::Properties> settings;
    std::unique_ptr<CharacterView> view;
    std::unique_ptr<scene::Publication> publication;
    uint64_t generation{}, components{}, hierarchy{};
    scene::ObjectId audition{};
    uint32_t first{};
};
} // namespace cosmic::content
