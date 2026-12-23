#pragma once

#include <Content/ProceduralGallery.hpp>
#include <Scene/Publication.hpp>

#include <array>
#include <stdexcept>

namespace cosmic::gallery {

// Host preference, independent of the authored camera and scene. Zero
// keeps existing projects and Studio layouts at native-resolution High.
enum class RenderQuality : uint32_t { High, Balanced, Ultra, Performance };

inline void configure(RendererOptions& options, RenderQuality quality) {
    options.renderScale = 1.f;
    // The renderer applies this to filtered High only, including after
    // switching back from another preset on a live Studio viewport.
    options.adaptiveCuts = true;
    switch (quality) {
    case RenderQuality::High: options.quality = RayQuality::High; break;
    case RenderQuality::Balanced: options.quality = RayQuality::Balanced; break;
    case RenderQuality::Ultra: options.quality = RayQuality::Ultra; break;
    case RenderQuality::Performance:
        options.quality = RayQuality::Balanced;
        if (options.debug == DebugView::Lit) options.renderScale = 2.f/3.f;
        break;
    default: throw std::invalid_argument("Unknown rendering quality");
    }
}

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

// Studio and Player resolve the same validated document against the
// same view. Keep the legacy gallery appearance for unauthored scenes.
inline void illuminate(View& view, std::span<const PointLight> lights,
                       const scene::EnvironmentSettings& env={}) {
    static_assert(uint32_t(scene::DisplayCurve::ACES)==uint32_t(ToneMap::ACES) &&
                  uint32_t(scene::DisplayCurve::AgX)==uint32_t(ToneMap::AgX) &&
                  uint32_t(scene::DisplayCurve::Filmic)==uint32_t(ToneMap::Filmic) &&
                  uint32_t(scene::DisplayCurve::Neutral)==uint32_t(ToneMap::Neutral));
    auto& sun=view.lighting.daylight;
    sun.direction=env.sunDirection;
    sun.color=env.sunColor;
    sun.skyTint=env.skyTint;
    sun.angularRadius=env.sunRadius;
    sun.skyRotation=env.skyRotation;
    view.lighting.sunLux=env.sunLux;
    view.lighting.skyLux=env.skyLux;
    view.lighting.ev100=env.ev100;
    view.lighting.emissionScale=env.emissionScale;
    view.lighting.points = lights;
    view.lens.whiteBalance=env.whiteBalance;
    view.lens.tint=env.tint;
    view.lens.bloom=env.bloom;
    view.lens.bloomAngle=env.bloomAngle;
    view.lens.vignette=env.vignette;
    view.lens.sharpness=env.sharpness;
    view.toneMap=ToneMap(env.toneMap);
}

} // namespace cosmic::gallery
