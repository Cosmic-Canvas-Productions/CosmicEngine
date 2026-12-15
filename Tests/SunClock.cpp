#include "../Samples/Renderer/Daylight.hpp"

#include <cmath>
#include <iostream>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T> void invalid(T fn) {
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Solar controls accepted invalid input");
}
} // namespace

void checkSunClock() {
    using namespace std::chrono;
    using cosmic::solarPosition;
    using sponza::parseUTC;
    for (auto s : {"", "2024-02-29", "2025-02-29T12:00:00Z", "2024-01-01T24:00:00Z",
                   "2020-01-10T10:60:00Z", "2020-01-01T15:00:00.Z", "2020-04-04T00:00:00+02:00",
                   "2020-04-04T00:00:o0Z", "2020-04-04T00:00:02.003xZ"})
        invalid([&] { parseUTC(s); });
    const auto t = parseUTC("2024-02-29T23:59:59.875Z");
    require(t + milliseconds{125} == parseUTC("2024-03-01T00:00:00Z"),"UTC leap day integration failed");
    invalid([&] { solarPosition(t,{-91,0}); });
    invalid([&] { solarPosition(t,{0,181}); });
    invalid([&] { solarPosition(t,{0,0,NAN}); });

    // NREL SPA example in Golden, Colorado. Use the unrefracted altitude.
    const auto example = parseUTC("2003-10-17T19:30:30Z");
    const auto golden = solarPosition(example,{39.742476,-105.1786});
    const auto az = glm::degrees(golden.azimuth), el = glm::degrees(golden.elevation);
    std::cout << "Solar reference, azimuth " << az << ", geometric altitude " << el << '\n';
    require(std::abs(az-194.340241) < 0.02 && std::abs(el-39.872046) < 0.02 &&
            std::abs(golden.distanceAU-0.99654) < 0.0002, "Sun position outside reference tolerance");
    const auto rotated = solarPosition(example,{39.742476,-105.1786,90});
    require(glm::length(rotated.direction - glm::dvec3(-golden.direction.z,golden.direction.y,
            golden.direction.x)) < 1e-12, "North rotation changed elevation or handedness");

    const auto solstice = parseUTC("2026-06-21T11:24:00Z");
    for (double lat : {-90.,-45.,0.,42.641,90.}) {
        for (int i = 0; i < 1440; ++i) {
            const auto sun = solarPosition(solstice+minutes{i},{lat,18.109,180});
            const double elevation = glm::degrees(sun.elevation);
            require(std::abs(glm::length(sun.direction)-1) < 1e-12 &&
                std::abs(std::sin(sun.elevation)-sun.direction.y) < 1e-12 &&
                (std::abs(lat) < 90 || std::abs(elevation-std::copysign(23.44,lat)) < 0.02),
                "Invalid solar path at high latitude");
        }
    }
    const auto winter = solarPosition(parseUTC("2026-01-03T00:00:00Z"),{});
    const auto summer = solarPosition(parseUTC("2026-07-04T00:00:00Z"),{});
    require(winter.angularRadius > summer.angularRadius && winter.distanceAU < summer.distanceAU &&
            std::abs(summer.angularRadius*summer.distanceAU - winter.angularRadius*winter.distanceAU) < 1e-12,
            "The apparent solar disk does not track orbital distance");

    sponza::LightControls controls;
    controls.air.enabled = true;
    controls.clock.start = solstice;
    controls.clock.rate = 1200;
    auto first = controls.apply(true);
    cosmic::LightState state;
    state.assign(first);
    auto next = first;
    controls.updateSun(next,1./30);
    require(!state.matches(next) && state.tracks(next), "Small solar steps did not retain interactive history");
    const float travel = state.solarTravel(next.daylight);
    require(travel > 0.56f && travel < 0.61f && state.solarTravel(first.daylight) == 0,
            "Solar displacement must scale with apparent disk size");
    auto wide = next.daylight;
    wide.angularRadius *= 2;
    require(std::abs(state.solarTravel(wide)*2 - travel) < 1e-6f, "Wider sun must cross shadow edges more slowly");
    next.daylight.atmosphere.ozone += 1;
    require(!state.tracks(next), "Solar motion hid an atmosphere edit");
    next = first;
    controls.updateSun(next,1./30);
    next.emissionScale = 0;
    require(!state.tracks(next), "Solar motion hid an emitter edit");
    next = first;
    controls.updateSun(next,3);
    require(!state.tracks(next), "An hour jump must invalidate temporal history");
    controls.air.clouds.coverage = 0.4f;
    controls.air.clouds.moving = true;
    first = controls.apply(true);
    state.assign(first);
    next = first;
    controls.updateSun(next,1./30);
    next.daylight.atmosphere.clouds.offset = {1,1};
    require(state.tracks(next) && !state.matches(next), "Wind and solar histories cannot advance together");
    next.daylight.atmosphere.clouds.offset = {4,0};
    require(!state.tracks(next), "Solar motion hid a cloud discontinuity");
    controls.diameter = 1.1f;
    controls.sunLux = 16000.f;
    controls.spaceLux = 80000.f;
    next = controls.apply(true);
    controls.updateSun(next,1);
    require(next.sunLux == 16000 && next.daylight.atmosphere.sourceLux == 80000 &&
            std::abs(glm::degrees(next.daylight.angularRadius)-0.55f) < 1e-6f,
            "Solar clock ignored authored lighting overrides");
}
