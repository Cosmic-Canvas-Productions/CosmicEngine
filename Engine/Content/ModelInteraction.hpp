#pragma once

#include <Content/Library.hpp>
#include <Scene/Publication.hpp>

#include <limits>

namespace cosmic::content {

// Scope a game interaction to the last published world. Studio's visible
// pixel inspection and physical collision masks stay independent of these
// authored switches. Both actions use the same geometric hit test.
enum class NodeAction { Select, Hover };

struct NodeRay {
    glm::dvec3 origin{},direction{};
    NodeAction action{};
    double reach=std::numeric_limits<double>::infinity();
    // Optional world-space tolerance for point and line primitives.
    double radius{};
};

struct NodeHit {
    scene::ObjectId object{};
    uint32_t section{},element{};
    double distance{};
    glm::dvec3 point{};
};

// Use on the target's owner thread. Skinning can materialize current
// sections lazily. Neither static nor posed vertex buffers are duplicated.
std::optional<NodeHit> interact(const NodeRay& query,const scene::Session& scene,
                                const scene::Publication& publication,const RenderScene& target,
                                std::span<const Mesh> meshes);

} // namespace cosmic::content
