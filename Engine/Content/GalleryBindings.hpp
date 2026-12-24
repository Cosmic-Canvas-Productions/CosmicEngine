#pragma once

#include <Content/ProceduralGallery.hpp>
#include <Scene/Publication.hpp>

#include <array>
#include <cmath>
#include <stdexcept>

namespace cosmic::gallery {

// Weather and shader animation follow the saved game clock. Scene
// revisions, the per-level input position and frame deltas stay local.
inline double gameSeconds(uint64_t origin, uint64_t elapsed) {
    if (elapsed > UINT64_MAX-origin) throw std::overflow_error("Game clock exhausted");
    return double(origin+elapsed)/120.0;
}

// Host preference, independent of the authored camera and scene. Zero
// keeps existing projects and Studio layouts at native-resolution High.
enum class RenderQuality : uint32_t { High, Balanced, Ultra, Performance };

// The low word selects a quality preset. A nonzero high word overrides
// its real-time input resolution in 1/30000 units, so halves, thirds
// and quarters are exact. Existing Player settings and views use zero.
inline void configure(RendererOptions& options, uint32_t profile) {
    const auto quality=RenderQuality(profile&0xffffu);
    const auto units=profile>>16;
    if (units && (units<15000 || units>30000)) throw std::invalid_argument("Invalid render scale");
    options.renderScale = 1.f;
    options.liveEffects = options.debug==DebugView::Lit;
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
    if (units && options.debug==DebugView::Lit) options.renderScale=float(units)/30000.f;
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

inline RenderEffects effects(const scene::EnvironmentSettings& env) {
    const bool sky=env.skyModel==scene::SkyModel::Atmosphere;
    return {.atmosphere=sky, .clouds=sky && env.cloudCoverage>0, .volumetrics=env.fogDensity>0,
            .metering=env.metering==scene::MeterMode::Automatic, .localExposure=env.localExposure>0,
            .depthOfField=env.apertureRadius>0, .motionBlur=env.shutter>0};
}

// Studio and Player resolve the same validated document against the
// same view. Keep the legacy gallery appearance for unauthored scenes.
inline void illuminate(View& view, std::span<const PointLight> lights,
                       const scene::EnvironmentSettings& env={}, double seconds=0, bool lit=true) {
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
    view.lighting.points=lights;
    view.lighting.compensation=env.compensation;
    view.lighting.film.coverage=env.wetness;
    view.lighting.film.pooling=env.pooling;
    if (env.skyModel==scene::SkyModel::Atmosphere) {
        auto& air=sun.atmosphere;
        air.enabled=lit;
        air.sourceLux=env.sourceLux;
        air.sourceTint=env.sunColor/glm::dot(env.sunColor,glm::vec3(.2126f,.7152f,.0722f));
        air.aerosol=env.aerosol;
        air.ozone=env.ozone;
        if (!lit) {
            // Diagnostics do not provision weather images. Keep the physical
            // direct sun in the light inspection pass.
            const auto beam=solarBeam(air,glm::clamp(glm::normalize(sun.direction).y,-1.f,1.f),sun.angularRadius);
            sun.color=beam.tint;
            view.lighting.sunLux=beam.illuminance;
        } else if (env.cloudCoverage>0) {
            auto& layer=air.clouds;
            layer.coverage=env.cloudCoverage;
            layer.base=env.cloudBase;
            layer.depth=env.cloudDepth;
            layer.extinction=env.cloudDensity;
            layer.moving=env.windX!=0 || env.windZ!=0;
            // Advect in world space with the same bounded coordinates as
            // the sandbox. Replays seek directly by simulation time.
            layer.offset={float(std::remainder(-seconds*env.windX,2e6)),
                          float(std::remainder(-seconds*env.windZ,2e6))};
        }
    }
    if (!lit) return;
    view.fog.extinction=env.fogDensity;
    view.fog.baseHeight=env.fogBase;
    view.fog.falloff=env.fogFalloff;
    view.fog.radius=env.fogRadius;
    view.fog.anisotropy=env.fogAnisotropy;
    view.fog.albedo=env.fogColor;
    view.fog.center=env.fogCenter;
    view.meter.manual=env.metering==scene::MeterMode::Manual;
    view.meter.minEV=env.minEV;
    view.meter.maxEV=env.maxEV;
    view.meter.speedUp=env.speedUp;
    view.meter.speedDown=env.speedDown;
    view.lens.localExposure=env.localExposure;
    view.focusDistance=env.focusDistance;
    view.apertureRadius=env.apertureRadius;
    view.shutter.fraction=env.shutter;
    view.lens.whiteBalance=env.whiteBalance;
    view.lens.tint=env.tint;
    view.lens.bloom=env.bloom;
    view.lens.bloomAngle=env.bloomAngle;
    view.lens.vignette=env.vignette;
    view.lens.sharpness=env.sharpness;
    view.toneMap=ToneMap(env.toneMap);
}

} // namespace cosmic::gallery
