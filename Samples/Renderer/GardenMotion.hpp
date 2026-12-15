#pragma once

#include "Garden.hpp"

namespace sponza {

// Analytic wind response. A frame can be evaluated directly at any time
// without replaying a simulation or depending on the camera frame rate.
class GardenMotion {
public:
    GardenMotion(std::span<const PlantRig> rigs, glm::vec2 breeze);
    ~GardenMotion();
    void evaluate(size_t index, double seconds);
    void append(std::vector<cosmic::PoseUpdate>& edits) const;
    uint32_t jointCount() const;

private:
    struct Plant;
    std::vector<Plant> plants;
};

} // namespace sponza
