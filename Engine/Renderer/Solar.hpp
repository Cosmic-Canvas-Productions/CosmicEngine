#pragma once

#include <glm/glm.hpp>
#include <chrono>

namespace cosmic {

// UTC clock with subsecond precision, including shutter samples.
using SolarTime = std::chrono::sys_time<std::chrono::duration<double>>;

struct SolarSite {
    double latitude{};  // degrees north, negative in the southern hemisphere
    double longitude{}; // degrees east of Greenwich
    double north{};     // world angle in degrees from +X toward +Z
};

struct SolarPosition {
    glm::dvec3 direction;   // unit vector toward the sun in a Y-up world
    double elevation;       // geometric radians above the local horizontal
    double azimuth;         // radians clockwise from north, [0,2pi)
    double angularRadius;   // radians
    double distanceAU;
};

// Geometric position before refraction. This matches the straight rays
// used by the atmosphere and the shadow integrator.
SolarPosition solarPosition(SolarTime time, SolarSite site);

} // namespace cosmic
