#pragma once

#include <Scene/Session.hpp>
#include <algorithm>
#include <stdexcept>

namespace cosmic::scene {

// One entry per independently simulated instance, sorted by mesh ID.
// Repeated asset IDs reserve private poses without changing catalog IDs.
using MotionPlan = std::vector<AssetId>;

inline MotionPlan planMotion(const Document& scene) {
    MotionPlan result;
    for (const auto& item:scene.objects)
        if (item.mesh && item.mesh->motion) result.push_back(item.mesh->asset);
    std::ranges::sort(result);
    return result;
}

inline MotionPlan planMotion(const Session& scene,std::span<const PlayReserve> pools) {
    auto result=planMotion(scene.document());
    if (result.empty()) return result;
    for (const auto& pool:pools) {
        if (!pool.capacity || pool.capacity>Document::maxObjects) throw std::invalid_argument("Invalid motion reserve");
        scene.world().visitSubtree(pool.root,[&](uint32_t slot) {
            const auto& item=scene.document().objects[slot];
            if (item.mesh && item.mesh->motion) {
                if (pool.capacity-1>Document::maxObjects-result.size())
                    throw std::length_error("Motion reserves exceed scene capacity");
                result.insert(result.end(),pool.capacity-1,item.mesh->asset);
            }
        });
    }
    std::ranges::sort(result);
    return result;
}

} // namespace cosmic::scene
