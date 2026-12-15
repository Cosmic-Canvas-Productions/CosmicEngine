#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace cosmic::animation {

inline constexpr uint32_t none = UINT32_MAX;
enum class Property : uint8_t { Translation, Rotation, Scale };
enum class Interpolation : uint8_t { Step, Linear, Cubic };
enum class Wrap : uint8_t { Clamp, Loop };

// Components use glTF coordinates and quaternion order (x,y,z,w).
// A static matrix can preserve a transformed ancestor which has no track.
struct Local {
    glm::vec3 translation{0};
    glm::vec4 rotation{0,0,0,1};
    glm::vec3 scale{1};
};
struct Node {
    uint32_t parent = none;
    Local rest{};
    std::optional<glm::mat4> matrix;
    std::string name;
};
struct Joint {
    uint32_t node = none;
    glm::mat4 inverseBind{1};
};
struct Channel {
    uint32_t node = none;
    Property property = Property::Translation;
    Interpolation interpolation = Interpolation::Linear;
    std::vector<float> times;
    // One value per time, or [in tangent, value, out tangent] for cubic.
    // Translation and scale use xyz with a zero w.
    std::vector<glm::vec4> values;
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
    Rig(std::vector<Node> nodes, std::vector<Joint> joints, std::vector<Clip> clips);
    Rig(const Rig&)=default;
    Rig& operator=(const Rig&)=default;
    std::span<const Node> nodes() const noexcept;
    std::span<const Joint> joints() const noexcept;
    std::span<const Clip> clips() const noexcept;
    double duration(uint32_t clip) const;
    // Element payload of a Pose, excluding the allocator and object headers.
    uint64_t poseBytes() const noexcept;
    // tick is local to this clip. alpha is a fraction of one fixed step.
    // Reduce a looping timeline before converting a long tick to seconds.
    Time atTick(uint32_t clip, uint64_t tick, uint32_t hertz, Wrap wrap = Wrap::Clamp,
                double alpha = 0) const;
private:
    struct Data;
    std::shared_ptr<const Data> data;
    friend class Pose;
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
    std::span<const glm::mat4> palette() const noexcept { return skin; }

    // Sample one clip or crossfade two in local space. Missing channels
    // use rest components. Returns true only for changed published data.
    bool sample(Time a, Time b={}, float weight=0);
private:
    Rig asset;
    uint64_t version{};
    std::pmr::vector<Local> first, second;
    std::pmr::vector<glm::mat4> local, model, skin, nextLocal, nextModel, nextSkin;
    std::pmr::vector<uint32_t> one, two;
    void read(Time request, std::span<Local> result, std::span<uint32_t> hints) const;
};

} // namespace cosmic::animation
