#include "InstanceCapture.hpp"

#include <cmath>
#include <stdexcept>

namespace cosmic::scene {

Document captureInstances(const RenderScene& source,const AssetBindings& assets,
                          Document anchors,const ResolveInstance& resolve) {
    auto parents=anchors.compile();
    const auto revision=source.instanceRevision();
    for (const auto& record:source.records()) {
        if (!record.visible()) continue;
        const InstanceHandle handle{source.id(),record.identity.x,record.identity.y};
        auto placement=resolve ? resolve(handle,source.key(handle),record) : std::optional(InstancePlacement{});
        if (revision!=source.instanceRevision()) throw std::logic_error("Scene changed during instance capture");
        if (!placement) continue;
        if (anchors.objects.size()>=Document::maxObjects || anchors.lastId==UINT64_MAX)
            throw std::length_error("Scene has no room or persistent IDs for captured instances");
        auto& next=anchors.objects.emplace_back();
        auto local=record.world;
        if (placement->parent) {
            const auto parent=parents->find(placement->parent);
            if (!parent) throw std::invalid_argument("Capture parent is not an authored anchor");
            const auto& world=parents->world(parent);
            const auto determinant=glm::determinant(glm::mat3(world));
            if (!std::isfinite(determinant) || determinant==0)
                throw std::invalid_argument("Cannot capture an instance under a singular anchor");
            local=glm::inverse(world)*local;
        }
        next.transform={++anchors.lastId,placement->parent,local};
        next.name=placement->name.empty() ? "Instance "+std::to_string(anchors.lastId) : std::move(placement->name);
        auto& mesh=next.mesh.emplace();
        if (record.identity.z>=assets.meshes.size()) throw std::invalid_argument("Missing captured mesh slot");
        mesh.asset=assets.meshes[record.identity.z];
        const auto bindings=source.materialBindings(handle);
        mesh.materials.reserve(bindings.size());
        for (auto slot:bindings) {
            if (slot>=assets.materials.size()) throw std::invalid_argument("Missing captured material slot");
            mesh.materials.push_back(assets.materials[slot]);
        }
    }
    parents.reset();
    (void)anchors.compile();
    return anchors;
}

} // namespace cosmic::scene
