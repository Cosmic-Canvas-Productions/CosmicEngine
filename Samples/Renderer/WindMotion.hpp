#pragma once

#include "GardenMotion.hpp"
#include "TextileMotion.hpp"
#include <Core/WorkBatch.hpp>

namespace sponza {

// Cloth patches and plant rigs are independent during evaluation. Publish
// the streams together so culling, lighting and motion see the same instant.
class WindMotion {
public:
    WindMotion(const cosmic::DeformationLayout& layout, std::span<const Panel> panels,
               std::span<const PlantRig> rigs, glm::vec2 breeze, unsigned workers = 0);
    void sample(cosmic::RenderScene& scene, double seconds);
    uint32_t jointCount() const { return plants.jointCount(); }
    uint32_t particleCount() const { return textiles.particleCount(); }

private:
    TextileMotion textiles;
    GardenMotion plants;
    cosmic::WorkBatch work;
    size_t clothJobs, totalJobs;
    std::vector<cosmic::PoseUpdate> edits;
    double sampled = -1;
    uint64_t sceneId{}, revision{};
};

} // namespace sponza
