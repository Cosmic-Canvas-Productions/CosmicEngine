#pragma once
#include <Renderer/Lighting.hpp>
#include "SunClock.hpp"

#include <cmath>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace sponza {
inline constexpr std::string_view dayNames[]{"noon", "morning", "golden", "blue", "night"};

inline cosmic::Lighting setting(unsigned index, bool indirect) {
    cosmic::Lighting rig;
    if (indirect) rig.ev100 = 9.35f;
    if (!index) return rig;

    struct Setting {
        float azimuth, elevation;
        float lux, skyLux;
        float sunK, skyK;
        float diameter, rotation, ev;
    };
    // These are photographic lighting studies using the imported luminance
    // distribution. Azimuth rotates from +X toward +Z in the FBX.
    constexpr Setting settings[]{
        {184, 55, 65000, 7500, 4560, 9600, 0.62f, 148, 9.15f},
        {2, 39, 46000, 3900, 3340, 10500, 0.76f, -23, 8.35f},
        {-9, 15, 0, 170, 2600, 18000, 0.53f, -23, 4.55f},
        {206, 67, 0.25f, 0.06f, 5200, 15500, 0.52f, 83, 5.85f}
    };
    const auto& s = settings[index-1];
    rig.sunLux = s.lux;
    rig.skyLux = s.skyLux;
    rig.ev100 = s.ev + (indirect ? 0.f : 1.6f);
    rig.daylight.direction = cosmic::sunDirection(glm::radians(s.azimuth), glm::radians(s.elevation));
    rig.daylight.angularRadius = glm::radians(s.diameter * 0.5f);
    rig.daylight.color = cosmic::blackbody(s.sunK);
    rig.daylight.skyTint = cosmic::blackbody(s.skyK);
    rig.daylight.skyRotation = glm::radians(s.rotation);
    return rig;
}

struct LightControls {
    unsigned settingIndex{};
    std::optional<float> ev100, sunLux, skyLux, lampScale, sunK, skyK, rotation, diameter;
    std::optional<glm::vec2> angles;
    cosmic::Atmosphere air;
    std::optional<float> spaceLux;
    float compensation{};
    SunClock clock;

    void updateSun(cosmic::Lighting& rig, double seconds) const {
        const auto position = clock.sample(seconds);
        auto& solar = rig.daylight;
        auto& medium = solar.atmosphere;
        solar.direction = glm::normalize(glm::vec3(position.direction));
        solar.moving = clock.rate != 0;
        if (!diameter) solar.angularRadius = float(position.angularRadius);
        if (!spaceLux) medium.sourceLux = float(130000. / (position.distanceAU * position.distanceAU));
        if (!sunLux) rig.sunLux = cosmic::solarBeam(medium,solar.direction.y,solar.angularRadius).illuminance;
    }

    cosmic::Lighting apply(bool indirect) const {
        auto rig = setting(settingIndex, indirect);
        rig.ev100 = ev100.value_or(rig.ev100);
        rig.compensation = compensation;
        rig.sunLux = sunLux.value_or(rig.sunLux);
        rig.skyLux = skyLux.value_or(rig.skyLux);
        rig.emissionScale = lampScale.value_or(rig.emissionScale);
        if (sunK) rig.daylight.color = cosmic::blackbody(*sunK);
        if (skyK) rig.daylight.skyTint = cosmic::blackbody(*skyK);
        if (rotation) rig.daylight.skyRotation = glm::radians(std::remainder(*rotation, 360.f));
        if (diameter) rig.daylight.angularRadius = glm::radians(*diameter * 0.5f);
        if (angles) rig.daylight.direction = cosmic::sunDirection(
            glm::radians(std::remainder(angles->x, 360.f)), glm::radians(angles->y));
        if (air.enabled) {
            if (rotation) throw std::invalid_argument("The physical sky follows --sun-angle. --sky-rotation rotates the panorama.");
            auto& solar = rig.daylight;
            auto& medium = solar.atmosphere;
            medium = air;
            medium.sourceLux = spaceLux.value_or(settingIndex == 4 ? 0.32f : 130000.f);
            medium.sourceTint = cosmic::blackbody(sunK.value_or(settingIndex == 4 ? 4400.f : 5778.f));
            medium.overrideSun = sunLux.has_value();
            medium.overrideSky = skyLux.has_value();
            medium.validate();
            solar.skyRotation = 0;
            solar.skyTint = skyK ? cosmic::blackbody(*skyK) : glm::vec3(1);
            if (!angles && settingIndex > 0) {
                constexpr float elevation[] = {0,32,8,-3.5f,67};
                const auto axis = solar.direction;
                solar.direction = cosmic::sunDirection(std::atan2(axis.z,axis.x),glm::radians(elevation[settingIndex]));
            }
            if (!diameter) solar.angularRadius = 0.00465f;
            if (!ev100) {
                constexpr float exposure[] = {9.85f,7.65f,6.35f,4.7f,5.85f};
                rig.ev100 = exposure[settingIndex] + (indirect ? 0.f : 1.6f);
            }
            if (clock.start) {
                updateSun(rig,0);
                return rig;
            }
            const auto beam = cosmic::solarBeam(medium,glm::clamp(glm::normalize(solar.direction).y,-1.f,1.f),
                                                solar.angularRadius);
            if (!sunLux) rig.sunLux = beam.illuminance;
        }
        return rig;
    }
};
}
