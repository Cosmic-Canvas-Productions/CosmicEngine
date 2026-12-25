#include "DragPreview.hpp"
#include <Scene/CameraRig.hpp>

#include <algorithm>
#include <stdexcept>

namespace cosmic::studio {

void DragPreview::bind(const scene::Session& scene, const RenderScene& target,
                       const scene::Publication& published, std::span<const scene::ObjectId> objects) {
    const auto& graph=scene.world();
    const auto lights=published.lights();
    sources.assign(lights.begin(),lights.end());
    const auto particles=published.particles();
    emitters.assign(particles.begin(),particles.end());
    const auto slots=published.lightSlots();
    rows.clear();
    roots.clear();
    roots.reserve(objects.size());
    std::vector<uint8_t> claimed(objects.size()>1 ? graph.size() : 0);
    for (auto object : objects) {
        const auto subject=graph.find(object);
        if (!subject) throw std::invalid_argument("Missing preview object");
        const auto above=graph.parent(subject);
        uint32_t group=uint32_t(rows.size());
        roots.push_back({group,above ? graph.world(above) : glm::mat4(1)});
        const auto affected=graph.subtree(subject);
        if (objects.size()==1) rows.reserve(affected.size());
        for (auto slot : affected) {
            if (!claimed.empty() && claimed.at(slot)++) throw std::invalid_argument("Overlapping preview branches");
            const auto& node=scene.document().objects[slot];
            if (slot!=subject.slot) {
                // Each subtree queues direct children of a parent together.
                const auto parent=graph.parent(graph.at(slot)).slot;
                while (group<rows.size() && rows[group].slot!=parent) ++group;
                if (group==rows.size()) throw std::logic_error("Invalid preview subtree order");
            }
            auto light=UINT32_MAX;
            if (node.light) {
                const auto source=std::ranges::find(slots,slot);
                if (source!=slots.end()) light=uint32_t(source-slots.begin());
            }
            uint32_t particle=UINT32_MAX;
            if (node.particles) {
                const auto it=std::ranges::lower_bound(emitters,node.transform.id,{},&ParticleSource::objectId);
                if (it==emitters.end() || it->objectId!=node.transform.id)
                    throw std::logic_error("Missing preview emitter");
                particle=uint32_t(it-emitters.begin());
            }
            std::optional<InstanceHandle> instance;
            if (node.mesh) {
                instance=target.find({node.transform.id,0});
                if (!instance) throw std::logic_error("Missing preview instance");
            }
            rows.push_back({slot,slot==subject.slot ? UINT32_MAX : group,light,particle,instance,node.transform.local,
                            glm::mat4(1),node.camera ? node.transform.id : 0,node.transform.id,
                            node.mesh ? node.mesh->attributes : scene::InstanceAttributes{}});
        }
    }
}

void DragPreview::apply(RenderScene& target, std::span<const glm::mat4> locals,
                        const scene::Publication& published,scene::CameraRig* cameras) {
    if (rows.empty() || roots.size()!=locals.size()) throw std::logic_error("Missing preview geometry");
    const auto lights=published.lights();
    if (lights.size()!=sources.size()) throw std::logic_error("Preview light population changed");
    std::ranges::copy(lights,sources.begin());
    for (size_t i=0;i<roots.size();++i) {
        const auto& root=roots[i];
        rows[root.first].world=root.basis*locals[i];
    }
    for (auto& row : rows) {
        if (row.parent!=UINT32_MAX) row.world=rows[row.parent].world*row.local;
        if (row.camera || row.source!=UINT32_MAX) {
            auto world=row.world;
            if (const auto* link=published.mount(row.object)) world*=link->node;
            if (row.camera && cameras) cameras->preview(row.camera,world);
            if (row.source!=UINT32_MAX) scene::positionLight(sources[row.source],world);
        }
        if (row.mesh) {
            auto world=row.world;
            if (const auto* placement=row.attributes.pose()) {
                const auto& node=placement->followNode ? published.sampledNode(row.object) : glm::mat4(1);
                world*=placement->transform(node);
            }
            target.setTransform(*row.mesh,world);
        }
        if (row.particle!=UINT32_MAX) emitters[row.particle].world=row.world;
    }
}

} // namespace cosmic::studio
