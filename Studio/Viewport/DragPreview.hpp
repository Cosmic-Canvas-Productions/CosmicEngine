#pragma once

#include <Content/ModelUpload.hpp>
#include <Scene/InstanceAttributes.hpp>

namespace cosmic::scene { class CameraRig; }

namespace cosmic::studio {

// A private copy of the disjoint branches below one editing handle. Capture the
// topology once per gesture in parent-first order. No reference into the
// session survives the sync call. An unchanged child still follows the
// pose of its nearest moved ancestor.
class DragPreview final {
public:
    void bind(const scene::Session&, const RenderScene&, const scene::Publication&, std::span<const scene::ObjectId>);
    void apply(RenderScene&,std::span<const glm::mat4> locals,const scene::Publication&,scene::CameraRig* cameras=nullptr);
    std::span<const PointLight> lights() const noexcept { return sources; }
    std::span<const ParticleSource> particles() const noexcept { return emitters; }
private:
    struct Row {
        uint32_t slot, parent, particle;
        std::optional<InstanceHandle> mesh;
        glm::mat4 local, world;
        scene::ObjectId camera,object;
        scene::InstanceAttributes attributes;
    };
    struct Root { uint32_t first; glm::mat4 basis; };
    struct Lamp { uint32_t slot, row; };
    std::vector<Root> roots;
    std::vector<Row> rows;
    std::vector<Lamp> lamps;
    std::vector<PointLight> sources;
    std::vector<ParticleSource> emitters;
};

} // namespace cosmic::studio
