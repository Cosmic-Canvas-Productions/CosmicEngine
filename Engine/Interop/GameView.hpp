#pragma once

#include <Scene/CameraSelection.hpp>
#include <stdexcept>

namespace cosmic::managed {

// Use one contract for scripted levels, exported game inspection and
// rendering. Validate the entire expanded population, including inactive
// copies which may all become visible during the same fixed tick.
inline scene::ObjectId playerCamera(const scene::Session& scene) {
    scene::CameraSelection outputs;
    outputs.select(scene);
    return outputs.requirePrimary();
}

} // namespace cosmic::managed
