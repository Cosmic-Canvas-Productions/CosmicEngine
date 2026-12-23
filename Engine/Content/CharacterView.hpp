#pragma once

#include <Content/Character.hpp>
#include <Renderer/StandardModel.hpp>
#include <Renderer/RenderScene.hpp>

namespace cosmic::content {

struct CharacterPose {
    animation::Time first{}, second{};
    float mix{};
};

// Upload payload counts source positions, indices, sections and shared
// textures, plus the lighting charts for each unique upload stream.
// Solver payload counts the arrays used for curve evaluation
// and skin palettes. Device allocations have their own renderer limit.
struct CharacterBudget {
    uint64_t uploadBytes=512ull<<20, solverBytes=256ull<<20;
};

// Binds a character to one or more independent animation slots. Multiple
// instances can share a slot without duplicating geometry or simulation.
// Keep geometry alive through renderer creation, then releaseUpload().
// The imported character may be dropped after construction. The rig,
// compact section maps and source material bindings stay with this view.
class CharacterView final {
public:
    explicit CharacterView(const Character& character, std::stop_token cancel={});
    static CharacterBudget required(const Character& character,uint32_t slots);
    CharacterView(const Character& character,uint32_t slots,CharacterBudget limits,std::stop_token cancel={});
    CharacterView(const CharacterView&)=delete;
    CharacterView& operator=(const CharacterView&)=delete;

    cosmic::Geometry geometry(const Environment* sky=nullptr) const &;
    cosmic::Geometry geometry(const Environment* = nullptr) const && = delete;
    void releaseUpload() noexcept { model.reset(); }
    const animation::Rig& rig() const noexcept { return actors.front().motion->rig(); }
    uint32_t slots() const noexcept { return uint32_t(actors.size()); }
    RenderScene& target() noexcept { return *scene; }
    InstanceHandle add(const glm::mat4& world=glm::mat4(1),uint32_t slot=0);

    // One atomic scene update across all material sections. Returns true
    // when the render scene changed. A new clip can yield the same skin.
    bool sample(animation::Time a, animation::Time b={}, float mix=0, WorkBatch* workers=nullptr);
    // Submit precisely one request per slot. A failure in any slot
    // preserves all previously visible palettes, bounds and revisions.
    bool sampleAll(std::span<const CharacterPose> poses,WorkBatch* workers=nullptr);
private:
    struct Actor {
        std::unique_ptr<animation::Pose> motion;
        CharacterPose previous;
        uint64_t published{};
    };
    std::vector<Actor> actors;
    std::unique_ptr<standard::Model> model;
    std::shared_ptr<const DeformationLayout> layout;
    std::unique_ptr<RenderScene> scene;
    std::vector<uint32_t> materials, remap;
    uint32_t firstActor{};
    std::vector<SkinTransform> transforms;
    std::vector<PoseUpdate> edits;
    PoseWorkspace storage;
    uint64_t presented{};
};

} // namespace cosmic::content
