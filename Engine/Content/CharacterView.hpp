#pragma once

#include <Content/Character.hpp>
#include <Content/TexturePolicy.hpp>
#include <Content/MotionView.hpp>
#include <Renderer/StandardModel.hpp>
#include <Renderer/RenderScene.hpp>

namespace cosmic::content {
class LevelAssets;
class SceneAssets;

struct CharacterPose {
    animation::Time first{}, second{};
    float mix{};
    animation::PoseLayers layers{};
};

// Upload payload counts source positions, indices, sections and shared
// textures, plus the lighting charts for each unique upload stream.
// Solver payload counts the arrays used for curve evaluation, skin
// palettes and morph poses. Device allocations have their own limit.
struct CharacterBudget {
    uint64_t uploadBytes=UINT64_MAX, solverBytes=256ull<<20;
    TexturePolicy textures{};

    // The host encodes an unconfigured upload ceiling as zero. Actual
    // charges still come from CharacterView::required, including shared
    // images, additional poses and the selected motion layout. This does
    // not change a caller-supplied byte budget, even a zero-byte one.
    static CharacterBudget presentation(uint32_t uploadMiB,uint32_t solverMiB,TexturePolicy policy) {
        return {uploadMiB ? uint64_t(uploadMiB)<<20 : UINT64_MAX,uint64_t(solverMiB)<<20,policy};
    }
};

// Binds a character to one or more independent animation slots. Multiple
// instances can share a slot without duplicating geometry or simulation.
// Keep geometry alive through renderer creation, then releaseUpload().
// The imported character may be dropped after construction. The rig,
// compact section maps and source material bindings stay with this view.
class CharacterView final {
public:
    explicit CharacterView(const Character& character, std::stop_token cancel={});
    static CharacterBudget required(const Character& character,uint32_t slots,TexturePolicy textures={});
    CharacterView(const Character& character,uint32_t slots,CharacterBudget limits,std::stop_token cancel={},
                  MotionView::Slots plan={});
    CharacterView(const CharacterMotion& character,const LevelAssets& selection,uint32_t slots,
                  CharacterBudget limits,std::stop_token cancel={},MotionView::Slots plan={});
    CharacterView(const Character& character,const SceneAssets& selection,uint32_t slots,
                  CharacterBudget limits,std::stop_token cancel={},MotionView::Slots plan={});
    CharacterView(const CharacterView&)=delete;
    CharacterView& operator=(const CharacterView&)=delete;

    cosmic::Geometry geometry(const Environment* sky=nullptr) const &;
    cosmic::Geometry geometry(const Environment* = nullptr) const && = delete;
    void releaseUpload() noexcept { model.reset(); }
    // Original staging charge, including additional simulation streams.
    uint64_t uploadBytes() const noexcept { return chargedUpload; }
    std::span<const scene::Publication::MotionSlot> motionSlots() const {
        return movement ? movement->slots() : std::span<const scene::Publication::MotionSlot>{};
    }
    void sampleMotion(const scene::Session& source,const scene::Publication& publication,WorkBatch* workers);
    const animation::Rig& rig() const noexcept { return actors.front().motion->rig(); }
    const animation::Pose& pose(uint32_t slot) const { return *actors.at(slot).motion; }
    const glm::mat4& nodeTransform(uint32_t slot,uint32_t node) const {
        return actors.at(slot).motion->models()[node];
    }
    std::span<const uint32_t> posedMaterials() const noexcept;
    uint32_t slots() const noexcept { return uint32_t(actors.size()); }
    std::span<const CharacterPart> bindings() const noexcept { return selected; }
    std::span<const uint32_t> meshSlots() const noexcept { return baseSlots; }
    RenderScene& target() noexcept { return *scene; }
    // add() places the first selected part. For a multi-part assembly call
    // addPart for each desired binding, with a shared world and pose slot.
    InstanceHandle add(const glm::mat4& world=glm::mat4(1),uint32_t slot=0);
    InstanceHandle addPart(scene::AssetId mesh,const glm::mat4& world=glm::mat4(1),uint32_t slot=0);

    // Skin in-place using a solved pose. CPU rest previews and dynamic
    // morphs share the same normal frame, extra influences and DQ bases.
    static void skin(const InfluenceTable& weights,size_t first,const animation::Pose& pose,
                     std::span<Vertex> vertices,std::span<glm::vec4> tangents);

    // One atomic scene update across all material sections. Returns true
    // when the render scene changed. A new clip can yield the same skin.
    bool sample(animation::Time a, animation::Time b={}, float mix=0, WorkBatch* workers=nullptr);
    // Submit precisely one request per slot. A failure in any slot
    // preserves all previously visible palettes, bounds and revisions.
    bool sampleAll(std::span<const CharacterPose> poses,WorkBatch* workers=nullptr);
private:
    struct Source;
    struct MaterialAnimation;
    std::shared_ptr<MaterialAnimation> artwork;
    static CharacterBudget required(const CharacterMotion& actor,const Source& library,uint32_t slots,TexturePolicy textures);
    CharacterView(const CharacterMotion& actor,const Source& library,uint32_t slots,CharacterBudget limits,
                  std::stop_token cancel,MotionView::Slots plan);
    struct MorphMesh {
        Mesh mesh;
        uint32_t firstInfluence{};
    };
    struct MorphSection {
        uint32_t mesh, first;
    };
    struct MorphFrame {
        std::vector<Vertex> vertices;
        std::vector<glm::vec4> tangents, colors;
        std::vector<glm::vec2> additionalUV;
        std::vector<glm::dvec3> normalSums;
        MorphFrame(const content::Geometry& mesh,uint32_t normalGroups);
        void sample(const CharacterMotion& source,const MorphMesh& mesh,const animation::Pose& pose);
    };
    struct Actor {
        std::unique_ptr<animation::Pose> motion;
        CharacterPose previous;
        uint64_t published{};
        bool layered=false;
        std::vector<MorphFrame> morphs{};
    };
    std::vector<Actor> actors;
    std::shared_ptr<const CharacterMotion> morphMotion;
    std::vector<MorphMesh> morphMeshes;
    std::vector<MorphSection> morphSections;
    std::unique_ptr<standard::Model> model;
    std::shared_ptr<const DeformationLayout> layout;
    std::unique_ptr<RenderScene> scene;
    std::vector<std::vector<uint32_t>> materials;
    std::vector<uint32_t> remap, rigidJoints;
    std::unique_ptr<MotionView> movement;
    uint32_t firstActor{},actorSections{};
    std::vector<CharacterPart> selected;
    std::vector<uint32_t> baseSlots;
    std::vector<SkinTransform> transforms;
    std::vector<glm::dmat3> jointBases;
    std::vector<PoseUpdate> edits;
    PoseWorkspace storage;
    uint64_t presented{}, chargedUpload{};
};

} // namespace cosmic::content
