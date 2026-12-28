#pragma once

#include "Library.hpp"
#include "OrderedSkin.hpp"
#include <Animation/Rig.hpp>
#include <Scene/Document.hpp>

namespace cosmic::content {

struct Influence {
    glm::uvec4 joints{};
    glm::vec4 weights{};
};
struct JointWeight {
    uint32_t joint{};
    float weight{};
    bool operator==(const JointWeight&) const = default;
};

// Most vertices use one four-lane record. Only skins with more influences
// need the additional, contiguous weights and per-vertex end offsets.
struct InfluenceTable {
    std::vector<Influence> rows;
    std::vector<uint32_t> ends;
    std::vector<JointWeight> extra;
    // Optional dual-quaternion fraction for each vertex. Uniformly
    // linear assets keep their original four-lane layout and footprint.
    std::vector<float> dual;
    // Empty unless some source needs ordered per-point deformation.
    std::vector<OrderedSkin> ordered;
    std::vector<double> rawWeights;
    // Sorted, sparse and per joint. Empty for ordinary additive skins.
    std::vector<AssociateFrame> associates;
    void validateOrdered(size_t vertex,uint32_t jointCount) const;
    void appendOrdered(const InfluenceTable& source,size_t count,uint32_t firstJoint,
                       std::span<const uint32_t> remap={});
    float dualWeight(size_t vertex) const noexcept { return dual.empty() ? 0.f : dual[vertex]; }
    glm::mat4 matrix(size_t vertex,std::span<const glm::mat4> palette,
                     std::span<const glm::dmat3> bases={}) const;
    // Update the position and return the same transform for normals and
    // tangents. Ordered products round once after evaluating the point.
    glm::mat4 transform(size_t vertex,std::span<const glm::mat4> palette,glm::vec3& position,
                        std::span<const glm::dmat3> bases={},std::span<const animation::PoseOrigin> origins={}) const;
    std::span<const JointWeight> additional(size_t vertex) const noexcept {
        if (ends.empty()) return {};
        const auto first=vertex ? ends[vertex-1] : 0u;
        return std::span(extra).subspan(first,ends[vertex]-first);
    }
};

// The same indexed skinning convention backs bounds and authored
// collision. The accepted motion asset already validated palette indices.
inline glm::mat4 skinMatrix(const Influence& influence,std::span<const glm::mat4> palette,
                            std::span<const JointWeight> extra={}) {
    glm::mat4 sum(0.f);
    for (unsigned j=0;j<4;++j)
        if (influence.weights[j]!=0) sum+=palette[influence.joints[j]]*influence.weights[j];
    for (const auto& w:extra) sum+=palette[w.joint]*w.weight;
    return sum;
}
inline glm::vec3 skinPosition(const Influence& influence,std::span<const glm::mat4> palette,glm::vec3 position,
                              std::span<const JointWeight> extra={}) {
    return glm::vec3(skinMatrix(influence,palette,extra)*glm::vec4(position,1));
}

struct CharacterOptions {
    // Omit node to import every reachable skin with its attached rigid meshes.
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
    // Assign new mesh IDs from the project's next free range. Legacy
    // standalone projects start at 1. Loaded motion always carries its IDs.
    scene::AssetId firstMesh=1;
};

// One deforming mesh placement. A body, clothing and a held prop can share
// one controller while kit-bashed instances on other objects play independently.
// Parent is the suggested actor mesh at import, not a runtime dependency.
struct CharacterPart {
    scene::AssetId mesh{}, parent{};
    uint32_t node{},rigNode{},firstVertex{},vertices{};
    bool operator==(const CharacterPart&) const = default;
};

// A separately controllable transform branch with no mesh. Track IDs
// are allocated alongside mesh IDs and never imply geometry or skinning.
struct CharacterTrack {
    scene::AssetId id{};
    uint32_t node{},rigNode{};
    bool operator==(const CharacterTrack&) const = default;
};

// Start offsets for one independent source in a composed rig. The first
// two sources are separated by an immutable identity node at firstNode-1
// of the second source. Appending actors never shifts an existing index.
struct CharacterSource {
    uint32_t firstNode{}, firstJoint{}, firstClip{}, firstPart{};
    bool operator==(const CharacterSource&) const = default;
};

struct CharacterEstimate {
    uint64_t uploadBytes{},solverBytes{},vertices{},indices{},sections{},remappedJoints{};
    uint32_t slots{},controllers{};
};

struct MorphStreams {
    std::span<Vertex> vertices;
    std::span<glm::vec4> tangents, colors;
    std::span<glm::vec2> additionalUV;
    // Optional reusable work area for polygon smoothing groups.
    std::span<glm::dvec3> normalSums{};
};

namespace detail {
struct MorphShape;
struct MorphAccess;
using MorphShapes = std::vector<std::shared_ptr<const MorphShape>>;
}

class Character;
class StreamPack;
using CharacterPtr = std::shared_ptr<const Character>;

// Animation data lives across levels independently of the selected
// geometry and texture pages. Indexed loads bind to the complete pack
// digest and validate the vertex count again when a skin is selected.
class CharacterMotion {
public:
    static std::shared_ptr<const CharacterMotion> openIndexed(const StreamPack& pack,
        const std::filesystem::path& motion,uint64_t motionLimitBytes,std::stop_token stop={});
    const animation::Rig& rig() const noexcept { return skeleton; }
    std::shared_ptr<const CharacterMotion> shareMotion() const {
        return std::shared_ptr<const CharacterMotion>(new CharacterMotion(*this));
    }
    // Saved cursors use project indices. Authoring binds a model first,
    // then identifies its clip independently of earlier models' node counts.
    Digest clipDigest(uint32_t index) const;
    Digest sourceClipDigest(uint32_t index) const;
    Digest skeletonDigest() const;
    Digest sourceSkeletonDigest(uint32_t sourceIndex) const;
    std::span<const Influence> influences() const noexcept { return motionData->weights.rows; }
    const InfluenceTable& influenceTable() const noexcept { return motionData->weights; }
    glm::vec3 skinPosition(uint32_t vertex,std::span<const glm::mat4> palette,glm::vec3 position,
                           std::span<const glm::dmat3> bases={},std::span<const animation::PoseOrigin> origins={}) const {
        influenceTable().transform(vertex,palette,position,bases,origins);
        return position;
    }
    std::span<const CharacterPart> parts() const noexcept { return motionData->bindings; }
    // A single source has implicit zero offsets and no composition table.
    std::span<const CharacterSource> sources() const noexcept { return motionData->sources; }
    const CharacterPart* part(scene::AssetId mesh) const noexcept;
    std::span<const CharacterTrack> nodeTracks() const noexcept { return motionData->tracks; }
    uint32_t node() const noexcept { return parts().empty() ? nodeTracks().front().node : parts().front().node; }
    uint32_t rigNode() const noexcept { return parts().empty() ? nodeTracks().front().rigNode : parts().front().rigNode; }
    bool hasMorphs(scene::AssetId mesh) const noexcept;
    // Ordered skin rows share the direct posed-vertex path used for morphs.
    bool usesPosedVertices(scene::AssetId mesh) const noexcept;
    uint32_t morphNormalCount(scene::AssetId mesh) const noexcept;
    // Validate a loaded page once. Keep its immutable geometry and
    // revision for repeated samples without retaining the whole library.
    Mesh bindMorph(const Mesh& mesh) const;
    // Sample all affected attributes in bind space. Pass the entire pose's
    // weights or an empty span for rest. Output sizes follow mesh.data.
    void morph(const Mesh& mesh,std::span<const float> weights,MorphStreams result,
               std::stop_token stop={}) const;
    void morphPositions(const Mesh& mesh,std::span<const float> weights,std::span<glm::vec3> positions,
                        std::stop_token stop={}) const;
    Bounds partBounds(const Mesh& mesh,const CharacterPart& binding,std::span<const glm::mat4> palette,
                      std::stop_token stop={},std::span<const float> weights={},
                      std::span<const glm::dmat3> bases={},std::span<const animation::PoseOrigin> origins={}) const;
    CharacterEstimate estimate(std::span<const Mesh> meshes,uint64_t payloadBytes,uint32_t slots) const;
    uint64_t motionBytes() const noexcept { return payload; }
    const std::optional<Digest>& indexedPack() const noexcept { return pack; }
    CharacterMotion& operator=(const CharacterMotion&)=delete;
    virtual ~CharacterMotion()=default;
protected:
    CharacterMotion(const CharacterMotion&)=default;
    CharacterMotion(animation::Rig rig,InfluenceTable influences,
        std::vector<CharacterPart> parts,uint64_t bytes,std::optional<Digest> identity={},
        std::vector<CharacterSource> sources={},detail::MorphShapes morphs={},std::vector<CharacterTrack> roots={})
        : skeleton(influences.dual.empty() && influences.ordered.empty() ? std::move(rig) : rig.withJointBases(!influences.ordered.empty())),
          motionData(std::make_shared<const Data>(Data{std::move(influences),std::move(parts),std::move(sources),
                                                      std::move(morphs),std::move(roots)})),
          payload(bytes), pack(identity) {}
private:
    friend struct detail::MorphAccess;
    friend class CharacterView;
    CharacterEstimate estimateBinding(std::span<const Mesh> meshes,uint64_t payloadBytes,uint32_t slots,
                                      bool requireTarget) const;
    struct Data {
        InfluenceTable weights;
        std::vector<CharacterPart> bindings;
        std::vector<CharacterSource> sources;
        detail::MorphShapes morphs;
        std::vector<CharacterTrack> tracks;
    };
    animation::Rig skeleton;
    std::shared_ptr<const Data> motionData;
    uint64_t payload{};
    std::optional<Digest> pack;
};

// Selected skinned meshes, rigid attachments, skeletons and TRS clips.
// Each final vertex has a primary row and zero or more additional weights.
// Joint numbers address the skin palette, not the file's node table.
class Character final : public CharacterMotion {
public:
    // Default only for old motion packs without an embedded mesh ID.
    static constexpr scene::AssetId legacyMesh=1;
    // The optional document is an import result only. Exported games
    // keep the edited scenes independently of the cooked model pair.
    const scene::Document* scenery() const noexcept { return placed.get(); }
    static CharacterPtr open(const std::filesystem::path& source, const CharacterOptions& options={},
                             std::stop_token stop={});
    // Editable projects retain the accepted glTF dependency set and a
    // regular library recipe. The rig and model are rebuilt together.
    static CharacterPtr createProject(const std::filesystem::path& source,const std::filesystem::path& directory,
        const CharacterOptions& options={},std::stop_token stop={});
    static CharacterPtr openEditable(const std::filesystem::path& recipe,uint64_t motionLimitBytes,
        unsigned workers=4,std::stop_token stop={},LibraryPtr previous={},std::string_view replacement={});
    // Returns null for a static library. No source geometry or motion is copied.
    static CharacterPtr fromLibrary(LibraryPtr library);
    // A verified model addition preserves prior part and channel indices.
    CharacterPtr withAddition(LibraryPtr next) const;
    // The existing controller cursors and joint layers must remain valid.
    void requirePlaybackLayout(const Character& replacement) const;
    // Publish a standard Model.cpack and a matching Motion.crig atomically
    // in a new directory. Playback does not need the original source files.
    void saveNew(const std::filesystem::path& directory, std::stop_token stop={}) const;
    // For a private export stage. A failed operation may leave the
    // model file in that unpublished directory. Use saveNew otherwise.
    void stageNew(const std::filesystem::path& model,const std::filesystem::path& motion,
                  std::stop_token stop={}) const;
    void stageIndexed(const std::filesystem::path& model,const std::filesystem::path& motion,
                      const std::filesystem::path& index,std::span<const std::filesystem::path> files,
                      std::stop_token stop={}) const;
    static CharacterPtr openPacked(const std::filesystem::path& directory, uint64_t motionLimitBytes=256ull<<20,
                                   unsigned workers=4, std::stop_token stop={});
    // Attach motion to an already accepted geometry pack. A source
    // recipe or any pack with different bytes is rejected.
    static CharacterPtr openMotion(LibraryPtr model,const std::filesystem::path& motion,
                                   uint64_t motionLimitBytes=256ull<<20,std::stop_token stop={});
    const LibraryPtr& library() const noexcept { return assets; }
    struct Controller { scene::ObjectId object; scene::AssetId script; };
    struct Placement { scene::ObjectId object; scene::AssetId mesh; uint32_t slot; bool track{}; };
    // This same check runs before scripts, on the level worker and in
    // renderer publication. A zero capacity selects the minimum needed.
    static uint32_t requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> scripts,
        uint32_t capacity=0,std::vector<Controller>* controllers=nullptr,std::span<const CharacterPart> parts={},
        std::vector<Placement>* placements=nullptr,scene::ObjectId preview=0,
        const scene::TransformGraph* live=nullptr,std::span<const CharacterTrack> tracks={});
    // Exact indexed bounds in rig space. Samples a private pose and walks
    // the source indices. Intended for tooling and camera framing.
    Bounds bounds(animation::Time time={}, std::stop_token stop={},scene::AssetId mesh=0) const;
    CharacterEstimate estimate(uint32_t slots) const {
        return CharacterMotion::estimate(assets->meshes(),assets->stats().payloadBytes,slots);
    }
    Character(const Character&)=delete;
    Character& operator=(const Character&)=delete;
private:
    static CharacterPtr convert(const std::filesystem::path& path,CharacterOptions options,
        std::stop_token stop,const std::filesystem::path& stage);
    Character(LibraryPtr next,const CharacterMotion& motion,std::unique_ptr<const scene::Document> scenery={})
        : CharacterMotion(motion),assets(std::move(next)),placed(std::move(scenery)) {}
    Character(LibraryPtr library, animation::Rig rig, InfluenceTable influences,
              std::vector<CharacterPart> parts,uint64_t bytes,std::vector<CharacterSource> sources={},
              detail::MorphShapes morphs={},std::vector<CharacterTrack> roots={})
        : CharacterMotion(std::move(rig),std::move(influences),std::move(parts),bytes,{},std::move(sources),
                          std::move(morphs),std::move(roots)),
          assets(std::move(library)) {}
    static CharacterPtr load(LibraryPtr model,const std::filesystem::path& motion,
                             uint64_t motionLimitBytes,unsigned workers,std::stop_token stop);
    LibraryPtr assets;
    std::unique_ptr<const scene::Document> placed;
};

} // namespace cosmic::content
