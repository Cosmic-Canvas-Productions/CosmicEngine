#pragma once

#include <Content/ProceduralGallery.hpp>
#include <Scene/Publication.hpp>

#include <array>

namespace cosmic::gallery {

// Keys follow the procedural provider's model slots. Document IDs and
// artist-facing names live in the project catalog, independent of order.
inline constexpr std::array<std::string_view,6> meshSources{
    "gallery/block","gallery/globe","gallery/column","gallery/ring","gallery/button","gallery/floor"
};
inline constexpr std::array<std::string_view,10> materialSources{
    "gallery/travertine","gallery/teak","gallery/gilt","gallery/turquoise","gallery/lapis",
    "gallery/porcelain","gallery/patina","gallery/inlay","gallery/basalt","gallery/emitter"
};

static_assert(meshSources.size() == Floor + 1 && materialSources.size() == Count + 1);

inline auto meshSlots(const standard::Model& gallery) {
    std::array<scene::MeshSlot,meshSources.size()> slots;
    for (uint32_t slot = 0; slot < slots.size(); ++slot)
        slots[slot] = {meshSources[slot],gallery.mesh(slot).primitiveCount,gallery.mesh(slot).bounds};
    return slots;
}

inline void illuminate(View& view, std::span<const PointLight> lights) {
    view.lighting.daylight.direction = {-.81f,.94f,.32f};
    view.lighting.daylight.color = {1.28f,.96f,.63f};
    view.lighting.daylight.skyTint = {.53f,.78f,1.54f};
    view.lighting.sunLux = 2400;
    view.lighting.skyLux = 1020;
    view.lighting.ev100 = 9.0f;
    view.lighting.points = lights;
    view.lens.bloom = .032f;
    view.lens.vignette = .32f;
}

} // namespace cosmic::gallery
