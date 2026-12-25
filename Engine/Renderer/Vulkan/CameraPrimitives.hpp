#pragma once
#include <Renderer/Renderer.hpp>
#include <unordered_map>
#include <vector>

namespace cosmic::vk {

// Points and lines are one-pixel camera primitives. They have no area
// for a secondary ray or shadow. Keep them out of the triangle AS and
// give primary paths an acceleration structure for their film footprint.
class CameraPrimitives {
public:
    void init(const Geometry& geometry);
    bool empty() const { return streams.empty(); }
    std::vector<glm::uvec4> build(const RenderScene& scene, std::span<const Draw> draws, size_t limit) const;

private:
    struct Stream {
        std::vector<glm::vec3> positions;
        std::vector<uint32_t> posed;
    };
    std::unordered_map<uint32_t, Stream> streams;
};

} // namespace cosmic::vk
