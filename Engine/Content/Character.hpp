#pragma once

#include "Library.hpp"
#include <Animation/Rig.hpp>
#include <Scene/Document.hpp>

namespace cosmic::content {

struct Influence {
    glm::uvec4 joints{};
    glm::vec4 weights{};
};

struct CharacterOptions {
    // When omitted, the scene must contain exactly one skinned mesh node.
    std::optional<uint32_t> node, scene;
    unsigned workers = 4;
    uint32_t textureSize = 512;
    bool approximate{}; // Explicit opt-in for existing material approximations
    // Additional to normal content limits. Counts source-order nodes, joints,
    // clips, channels, their key arrays, name bytes and final influences.
    // Excludes allocator overhead, scratch, decoded buffers and solver indices.
    uint64_t motionLimitBytes = 256ull<<20;
    bool withScenery{}; // Also place the chosen scene's rigid meshes in an editable document.
    // Same units as an ordinary model. Bake the skin in bind space and
    // rigid scenery in mesh space. Zero preserves the chart-free format.
    float chartDensity = 16;
};

class Character;
using CharacterPtr = std::shared_ptr<const Character>;

// One selected skinned mesh, its materials, skeleton and TRS clips.
// A vertex has one entry in influences(), including split flat corners.
// Joint numbers address the skin palette, not the file's node table.
class Character final {
public:
    // The importer assigns the character first. Rigid assets follow in
    // source order and may share materials and textures with the skin.
    static constexpr scene::AssetId skinMesh=1;
    // The optional document is an import result only. Exported games
    // keep the edited scenes independently of the cooked model pair.
    const scene::Document* scenery() const noexcept { return placed.get(); }
    static CharacterPtr open(const std::filesystem::path& source, const CharacterOptions& options={},
                             std::stop_token stop={});
    // Publish a standard Model.cpack and a matching Motion.crig atomically
    // in a new directory. Playback does not need the original source files.
    void saveNew(const std::filesystem::path& directory, std::stop_token stop={}) const;
    // For a private export stage. A failed operation may leave the
    // model file in that unpublished directory. Use saveNew otherwise.
    void stageNew(const std::filesystem::path& model,const std::filesystem::path& motion,
                  std::stop_token stop={}) const;
    static CharacterPtr openPacked(const std::filesystem::path& directory, uint64_t motionLimitBytes=256ull<<20,
                                   unsigned workers=4, std::stop_token stop={});
    // Attach motion to an already accepted geometry pack. A source
    // recipe or any pack with different bytes is rejected.
    static CharacterPtr openMotion(LibraryPtr model,const std::filesystem::path& motion,
                                   uint64_t motionLimitBytes=256ull<<20,std::stop_token stop={});
    const LibraryPtr& library() const noexcept { return assets; }
    const animation::Rig& rig() const noexcept { return skeleton; }
    std::span<const Influence> influences() const noexcept { return weights; }
    struct Controller { scene::ObjectId object; scene::AssetId script; };
    // This same check runs before scripts, on the level worker and in
    // renderer publication. A zero capacity selects the minimum needed.
    static uint32_t requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> scripts,
        uint32_t capacity=0,std::vector<Controller>* controllers=nullptr);
    // Exact indexed bounds in rig space. Samples a private pose and walks
    // the source indices. Intended for tooling and camera framing.
    Bounds bounds(animation::Time time={}, std::stop_token stop={}) const;
    uint32_t node() const noexcept { return selected; }
    uint64_t motionBytes() const noexcept { return payload; }
    Character(const Character&)=delete;
    Character& operator=(const Character&)=delete;
private:
    Character(LibraryPtr library, animation::Rig rig, std::vector<Influence> influences,
              uint32_t index, uint64_t bytes,std::unique_ptr<const scene::Document> scenery={});
    static CharacterPtr load(LibraryPtr model,const std::filesystem::path& motion,
                             uint64_t motionLimitBytes,unsigned workers,std::stop_token stop);
    LibraryPtr assets;
    animation::Rig skeleton;
    std::vector<Influence> weights;
    uint32_t selected{};
    uint64_t payload{};
    std::unique_ptr<const scene::Document> placed;
};

} // namespace cosmic::content
