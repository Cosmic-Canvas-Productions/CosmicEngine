#pragma once
#include <Core/AttributeFormat.hpp>

#include <glm/mat4x4.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cosmic::scene {

// The semantics belong to the author. _COLOR, _ID and application data
// travel with a placed mesh without imposing a particular shading rule.
struct InstanceAttribute {
    std::string name;
    attributes::ChannelScalar scalar{};
    uint32_t rows{}, columns=1;
    bool normalized{};
    std::vector<uint8_t> values;
    double component(uint32_t index) const {
        return attributes::component(values,scalar,normalized,index);
    }
    bool operator==(const InstanceAttribute&) const = default;
};

// Mesh-local instance transform applied after morphing. For a rigid
// animated part, the sampled node transform encloses this placement.
// Skinning already applies the joint hierarchy in model space.
struct InstancePose {
    glm::mat4 local{1};
    bool followNode{};
    glm::mat4 transform(const glm::mat4& node) const noexcept {
        return followNode ? node*local : local;
    }
    bool operator==(const InstancePose&) const = default;
};

class InstanceAttributes {
    struct Block {
        std::vector<InstanceAttribute> fields;
        std::optional<InstancePose> pose;
        bool operator==(const Block&) const = default;
    };
public:
    InstanceAttributes()=default;
    explicit InstanceAttributes(std::vector<InstanceAttribute> fields,std::optional<InstancePose> pose={});
    const InstancePose* pose() const noexcept { return data && data->pose ? &*data->pose : nullptr; }
    bool empty() const noexcept { return !data; }
    std::span<const InstanceAttribute> all() const noexcept {
        return data ? std::span<const InstanceAttribute>(data->fields) : std::span<const InstanceAttribute>{};
    }
    const InstanceAttribute* find(std::string_view semantic) const;
    size_t storageBytes() const noexcept;
    bool operator==(const InstanceAttributes& rhs) const;
private:
    std::shared_ptr<const Block> data;
};

} // namespace cosmic::scene
