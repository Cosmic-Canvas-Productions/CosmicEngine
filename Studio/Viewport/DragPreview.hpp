#pragma once

#include <Content/ModelUpload.hpp>

namespace cosmic::studio {

// A private copy of the transforms below one editing handle. Capture the
// topology once per gesture in parent-first order. No reference into the
// session survives the sync call. An unchanged child still follows the
// pose of its nearest moved ancestor.
class DragPreview final {
public:
    void bind(const scene::Session&, const RenderScene&, const scene::Publication&, scene::ObjectId);
    void apply(RenderScene&, const glm::mat4& local);
    std::span<const PointLight> lights() const noexcept { return sources; }
private:
    struct Row {
        uint32_t slot, parent, source;
        std::optional<InstanceHandle> mesh;
        glm::mat4 local, world;
    };
    glm::mat4 basis{1};
    std::vector<Row> rows;
    std::vector<PointLight> sources;
};

} // namespace cosmic::studio
