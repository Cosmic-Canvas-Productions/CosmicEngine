#pragma once

#include "DecorationScene.hpp"

namespace sponza {
enum class Fabric { Off, Banners, Shade, Both };

struct Panel {
    uint32_t primitive, columns, rows; // complete grid, including both boundaries
    glm::mat4 world;
    bool canopy;
};

// A sample asset assembled alongside the imported scene. Shares the ordinary
// mesh, material, card and tracing paths, including instancing and cutouts.
void addTextiles(DecorationScene& scene, Fabric setting, float transmission,
                 std::vector<Panel>* animation = nullptr);
} // namespace sponza
