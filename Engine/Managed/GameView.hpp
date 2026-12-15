#pragma once

#include <Scene/Document.hpp>
#include <stdexcept>

namespace cosmic::managed {

// Use one contract for scripted levels, exported game inspection and
// rendering. Validate the entire expanded population, including inactive
// copies which may all become visible during the same fixed tick.
inline scene::ObjectId playerCamera(const scene::Document& doc) {
    scene::ObjectId camera{};
    unsigned lights{};
    for (const auto& object : doc.objects) {
        if (!camera && object.camera) camera=object.transform.id;
        if (object.light && ++lights>64)
            throw std::invalid_argument("The player supports up to 64 local lights");
    }
    if (!camera) throw std::invalid_argument("The scene needs a camera");
    return camera;
}

} // namespace cosmic::managed
