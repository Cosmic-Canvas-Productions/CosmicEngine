#pragma once

#include <Content/CharacterView.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::content {

// Integer cursors cross the player boundary without reducing their
// precision. UINT32_MAX means the source rest pose. Loop bits belong
// to the first and second cursors, respectively.
struct CharacterFrame {
    scene::ObjectId object{};
    scene::AssetId script{};
    uint64_t firstTick{}, secondTick{};
    uint32_t firstClip=animation::none, secondClip=animation::none, loops{};
    float mix{};
};

// Each attached controller owns an independent deformation slot. Meshes
// without a controller share one rest slot. Slots can be reserved for a
// group of levels and reused in persistent object order at each crossing.
class CharacterScene final {
public:
    CharacterScene(const Character& asset,const scene::Session& initial,
                   std::span<const scene::AssetId> controllers,uint32_t reserve=0,
                   CharacterBudget limits={},std::stop_token cancel={});
    // Prepare GPU input outside the project lock. The first publication
    // must supply the controller list and current scene.
    CharacterScene(const Character& asset,uint32_t reserve,CharacterBudget limits,std::stop_token cancel={});
    CharacterScene(const CharacterScene&)=delete;
    CharacterScene& operator=(const CharacterScene&)=delete;
    // The controller type list must be sorted, unique and nonzero.
    // The minimum includes an unanimated slot only when needed.
    static uint32_t requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> controllers);

    cosmic::Geometry geometry() const & { return view->geometry(); }
    cosmic::Geometry geometry() const && = delete;
    void releaseUpload() noexcept { view->releaseUpload(); }
    RenderScene& target() noexcept { return view->target(); }
    uint32_t slots() const noexcept { return view->slots(); }
    uint32_t controllers() const noexcept { return uint32_t(owners.size()); }
    const scene::Publication& bindings() const;
    std::span<const PointLight> lights() const { return bindings().lights(); }
    // Rebuild object bindings only when the scene or component layout changes.
    ExtractionStats publish(const scene::Session& scene,WorkBatch* workers=nullptr);
    ExtractionStats publishWithControllers(const scene::Session& scene,std::span<const scene::AssetId> controllers,
                                           WorkBatch* workers=nullptr,scene::ObjectId previewObject=0);
    // Tooling can audition a single actor before any scripts are attached.
    // Its deformation slot is separate from other actors at rest.
    static uint32_t previewSlots(const scene::Document& scene,scene::ObjectId actor);
    // One row per attached controller in persistent owner order.
    bool sample(std::span<const CharacterFrame> frames,uint32_t hertz,WorkBatch* workers=nullptr);
private:
    std::vector<scene::AssetId> meshes, materials, types;
    std::vector<uint32_t> meshSlots;
    std::vector<Character::Controller> owners;
    std::vector<CharacterPose> requests;
    std::unique_ptr<CharacterView> view;
    std::unique_ptr<scene::Publication> publication;
    uint64_t generation{}, components{};
    scene::ObjectId audition{};
    uint32_t first{};
};
} // namespace cosmic::content
