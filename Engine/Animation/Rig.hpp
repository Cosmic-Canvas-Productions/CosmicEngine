#pragma once

#include "Parameters.hpp"
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace cosmic::animation {

inline constexpr uint32_t none = UINT32_MAX;
enum class Property : uint8_t { Translation, Rotation, Scale, Weights, Parameter };
enum class Interpolation : uint8_t { Step, Linear, Cubic, WeightCurves, TransformCurves };
enum class Wrap : uint8_t { Clamp, Loop };

// Components use glTF coordinates and quaternion order (x,y,z,w).
// A static matrix can preserve a transformed ancestor which has no track.
// A zero scale is valid in a pose. Inverse binds must be invertible.
struct Local {
    glm::vec3 translation{0};
    glm::vec4 rotation{0,0,0,1};
    glm::vec3 scale{1};
};
struct LocalEdit {
    uint32_t node=none;
    Local value;
};
struct PoseLayers {
    // Frozen local components before a new fade, with final per-node edits.
    // Empty spans request ordinary clip playback. Edits use node order.
    std::span<const Local> outgoing{};
    std::span<const LocalEdit> edits{};
    // The captured scalar block starts with morph weights followed by
    // weighted property values and their transition influence.
    std::span<const float> outgoingWeights{};
    bool empty() const noexcept { return outgoing.empty() && edits.empty() && outgoingWeights.empty(); }
};
struct Node {
    uint32_t parent = none;
    Local rest{};
    std::optional<glm::mat4> matrix;
    std::string name;
    // Local visibility, selection and hover restrictions. Bits 0 to 2
    // are inherited independently. They do not disable the camera or TRS.
    uint8_t nodeFlags{};
};
struct Joint {
    uint32_t node = none;
    glm::mat4 inverseBind{1};
};
// Native rest rotations can be needed to choose the hemisphere of an
// exact half-turn pair even when the file contains no animation clips.
struct RestBasis {
    uint32_t node=none;
    glm::dvec4 rotation{0,0,0,1};
    glm::dvec3 scale{1};
};
// Ordered products can cancel large local and bind translations. Store
// only the components that cannot be represented by the public float TRS.
struct SourceOrigin {
    uint32_t slot{};
    glm::dvec3 value{};
    bool operator==(const SourceOrigin&) const = default;
};
struct SourceOrigins {
    std::vector<SourceOrigin> nodes,joints;
    bool empty() const noexcept { return nodes.empty() && joints.empty(); }
    const glm::dvec3* bind(uint32_t slot) const noexcept;
};
// A node's weights occupy [offsets[i],offsets[i+1]) in source target
// order. Rigs without morphs keep all arrays empty.
struct MorphLayout {
    std::vector<uint32_t> offsets;
    std::vector<float> rest;
    // Per-node slot numbers in stable name order. Used only for identities
    // and checkpoints. Absent on legacy clips. Playback always uses the
    // original authoring order, including for matrix-only nodes.
    std::vector<uint32_t> targetOrder;
};
struct Channel {
    uint32_t node = none;
    Property property = Property::Translation;
    Interpolation interpolation = Interpolation::Linear;
    std::vector<float> times;
    // One value per time, or [in tangent, value, out tangent] for cubic.
    // Translation and scale use xyz with a zero w. Each morph sample
    // uses ceil(width/4) consecutive vectors with zero tail padding.
    // Cubic groups all incoming tangents, then values, then outgoing.
    std::vector<glm::vec4> values;
    // Independently timed, layered scalar curves carry their own keys.
    // In this case times holds only the clip boundaries and values is empty.
    std::vector<uint8_t> curves;
    // A weight array may have independent samplers for individual
    // targets. "none" selects the complete array in authored order.
    uint32_t element=none;
    uint32_t parameter=none;
};
struct Clip {
    std::string name;
    std::vector<Channel> channels;
};
struct Time {
    uint32_t clip = none;  // none requests the original rest pose.
    double seconds{};
    Wrap wrap = Wrap::Clamp;
};

// Validated immutable data. Source node order and palette order are both
// retained. The solver builds a separate parent-first evaluation order.
// Copies share their storage and can be sampled concurrently by many poses.
class Rig final {
public:
    static constexpr uint32_t maxNodes=65536, maxClips=4096, maxChannels=262144, maxKeys=4194304;
    static constexpr uint32_t maxWeights=4'194'304;
    Rig(std::vector<Node> nodes, std::vector<Joint> joints, std::vector<Clip> clips, MorphLayout morphs={},
        std::vector<glm::dmat3> bindBases={}, std::vector<RestBasis> restBases={},
        std::vector<Parameter> parameters={}, SourceOrigins origins={});
    std::span<const Parameter> parameters() const noexcept;
    std::span<const Parameter> parameters(uint32_t node) const;
    size_t scalarCount() const noexcept {
        return morphs().rest.size()+ParameterValue::stride*parameters().size();
    }
    const MorphLayout& morphs() const noexcept;
    std::span<const float> restWeights(uint32_t node) const;
    Rig(const Rig&)=default;
    Rig& operator=(const Rig&)=default;
    std::span<const Node> nodes() const noexcept;
    bool hasNodeFlags() const noexcept;
    std::span<const Joint> joints() const noexcept;
    // Optional source precision for the rotation and signed scale of all
    // inverse binds. Absent for standard glTF and affine-only rigs.
    std::span<const glm::dmat3> inverseBindBases() const noexcept;
    std::span<const RestBasis> restBases() const noexcept;
    const SourceOrigins& sourceOrigins() const noexcept;
    std::span<const Clip> clips() const noexcept;
    double duration(uint32_t clip) const;
    // Element payload of a Pose, excluding the allocator and object headers.
    uint64_t poseBytes() const noexcept;
    // Preserve native curve rotations through joint composition for
    // dual-quaternion skinning. The immutable rig data remains shared.
    Rig withJointBases(bool ordered=false) const noexcept {
        Rig copy(*this);
        copy.preciseBases=true;
        copy.preciseOrigins|=ordered;
        return copy;
    }
    // Validate continuous cubic rotation and value ranges, followed
    // by bounded hierarchy probes. Throws with the affected clip and node.
    // Low-level tools may still sample a draft rig before invoking this.
    void validateMotion(std::stop_token stop={}) const;
    // tick is local to this clip. alpha is a fraction of one fixed step.
    // Reduce a looping timeline before converting a long tick to seconds.
    Time atTick(uint32_t clip, uint64_t tick, uint32_t hertz, Wrap wrap = Wrap::Clamp,
                double alpha = 0) const;
private:
    struct Data;
    std::shared_ptr<const Data> data;
    bool preciseBases{},preciseOrigins{};
    friend class Pose;
};

// Retain the exact rank loss from the hierarchy. A rotated child of
// an axis-collapsed parent can have three nonzero columns and a tiny
// nonzero determinant after rounding. It still has no affine inverse.
struct PoseOrigin {
    glm::dvec3 position{};
    bool collapsed{};
    bool operator==(const PoseOrigin&) const = default;
};

// Owner-thread sampler. All arrays are allocated during construction.
// Results are borrowed until the next successful pose change. A rejected
// sample preserves the previous matrices and revision. The rig-space
// palette already includes inverse bind. Do not apply a mesh node twice.
class Pose final {
public:
    explicit Pose(const Rig& rig, std::pmr::memory_resource* storage = std::pmr::get_default_resource());
    Pose(const Pose&)=delete;
    Pose& operator=(const Pose&)=delete;
    const Rig& rig() const noexcept { return asset; }
    uint64_t revision() const noexcept { return version; }
    std::span<const glm::mat4> locals() const noexcept { return local; }
    std::span<const glm::mat4> models() const noexcept { return model; }
    uint8_t nodeFlags(size_t index) const { return restrictions.empty() ? 0 : restrictions.at(index); }
    std::span<const glm::mat4> palette() const noexcept { return skin; }
    std::span<const glm::dmat3> jointBases() const noexcept { return bases; }
    // Ordered products can magnify the rounding of a translation by
    // successive inverse mesh scales. Only these rigs need precise origins.
    std::span<const PoseOrigin> jointOrigins() const noexcept { return origins; }

    std::span<const float> weights() const noexcept {
        return std::span(currentWeights).first(asset.morphs().rest.size());
    }
    ParameterValue parameter(size_t index) const;

    // Sample one clip or crossfade two in local space. Missing channels
    // use rest components. Returns true only for changed published data.
    bool sample(Time a, Time b={}, float weight=0, PoseLayers layers={},std::span<Local> capture={},
                std::span<float> captureWeights={});
    uint32_t failedNode() const noexcept { return failed; }
    // Sample scratch is valid only immediately after a successful sample.
    // Read locals() for a matrix-only node instead of its placeholder TRS.
    std::span<const Local> components() const noexcept { return first; }
private:
    Rig asset;
    uint64_t version{};
    mutable uint32_t failed=none;
    std::pmr::vector<Local> first, second;
    std::pmr::vector<glm::mat4> local, model, skin, nextLocal, nextModel, nextSkin;
    std::pmr::vector<uint32_t> one, two;
    std::pmr::vector<float> currentWeights, nextWeights, otherWeights;
    std::pmr::vector<uint8_t> restrictions;
    std::pmr::vector<std::optional<glm::dmat3>> sampledBases;
    std::pmr::vector<glm::dmat3> bases, nextBases;
    std::pmr::vector<PoseOrigin> sampledOrigins, origins, nextOrigins;
    void read(Time request, std::span<Local> result, std::span<uint32_t> hints, std::span<float> weights,
              std::span<std::optional<glm::dmat3>> precise={},std::span<PoseOrigin> precisePosition={}) const;
};

} // namespace cosmic::animation
