#include "DragPreview.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::studio {

void DragPreview::bind(const scene::Session& scene, const RenderScene& target,
                       const scene::Publication& published, scene::ObjectId object) {
    const auto& graph=scene.world();
    const auto subject=graph.find(object);
    if (!subject || scene.playing() || scene.selection()!=object)
        throw std::invalid_argument("Inspect the selected edit object before dragging");
    const auto above=graph.parent(subject);
    basis=above ? graph.world(above) : glm::mat4(1);
    const auto lights=published.lights();
    sources.assign(lights.begin(),lights.end());
    const auto slots=published.lightSlots();
    const auto affected=graph.subtree(subject);
    rows.clear();
    rows.reserve(affected.size());
    uint32_t group=0;
    for (auto slot : affected) {
        const auto& node=scene.document().objects[slot];
        if (slot!=subject.slot) {
            // TransformGraph::subtree queues each parent's direct children
            // consecutively. Walk the parent groups exactly once.
            const auto parent=graph.parent(graph.at(slot)).slot;
            while (group<rows.size() && rows[group].slot!=parent) ++group;
            if (group==rows.size()) throw std::logic_error("Invalid preview subtree order");
        }
        auto light=UINT32_MAX;
        if (node.light) {
            const auto source=std::ranges::find(slots,slot);
            if (source==slots.end()) throw std::logic_error("Missing preview light");
            light=uint32_t(source-slots.begin());
        }
        std::optional<InstanceHandle> instance;
        if (node.mesh) {
            instance=target.find({node.transform.id,0});
            if (!instance) throw std::logic_error("Missing preview instance");
        }
        rows.push_back({slot,group,light,instance,node.transform.local,glm::mat4(1)});
    }
}

void DragPreview::apply(RenderScene& target, const glm::mat4& local) {
    if (rows.empty()) throw std::logic_error("Missing preview geometry");
    rows.front().world=basis*local;
    for (size_t i=1;i<rows.size();++i) {
        auto& row=rows[i];
        row.world=rows[row.parent].world*row.local;
    }
    for (const auto& row : rows) {
        if (row.mesh) target.setTransform(*row.mesh,row.world);
        if (row.source!=UINT32_MAX) sources[row.source].position=glm::vec3(row.world[3]);
    }
}

} // namespace cosmic::studio
