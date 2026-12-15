#include "Atmosphere.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace cosmic {

void Atmosphere::validate() const {
    if (!(clouds.coverage >= 0 && clouds.coverage <= 1 && clouds.base >= 300 && clouds.base <= 12000 &&
          clouds.depth >= 100 && clouds.depth <= 8000 && clouds.extinction >= 0 && clouds.extinction <= 0.2f &&
          glm::all(glm::lessThanEqual(glm::abs(clouds.offset),glm::vec2(1e6f)))))
        throw std::invalid_argument("Invalid cloud coverage, height, extinction or weather offset");
    if (!(altitude >= 0 && altitude <= 10000 && aerosol >= 0 && aerosol <= 12 &&
          ozone >= 0 && ozone <= 1000 && anisotropy >= 0 && anisotropy <= 0.95f &&
          sourceLux >= 0 && sourceLux <= 1e6f && glm::all(glm::greaterThanEqual(ground,glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(ground,glm::vec3(0.95f))) &&
          glm::all(glm::greaterThanEqual(sourceTint,glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(sourceTint,glm::vec3(64))) &&
          glm::dot(sourceTint,glm::vec3(0.2126f,0.7152f,0.0722f)) > 1e-6f))
        throw std::invalid_argument("Invalid atmosphere, observer altitude or source illuminance");
}

SolarBeam solarBeam(const Atmosphere& air, float elevationSine, float angularRadius) {
    air.validate();
    if (!(elevationSine >= -1 && elevationSine <= 1 && angularRadius >= 0.0001f && angularRadius <= 0.2f))
        throw std::invalid_argument("Invalid atmospheric source direction or size");
    constexpr glm::vec3 weights{0.2126f,0.7152f,0.0722f};
    const auto source = air.sourceTint / glm::dot(air.sourceTint,weights);
    const double height = air.altitude / 1000.0;
    const double r = planetRadiusKm + height, limit = planetRadiusKm + atmosphereHeightKm;
    const double horizon = -std::sqrt(height*(2*planetRadiusKm+height))/r;
    const double mu = std::max(double(elevationSine),horizon);
    const double dip = (std::asin(double(elevationSine)) - std::asin(horizon)) / angularRadius;
    if (dip <= -1) return {{0,0,0},source,0};
    const double fraction = dip >= 1 ? 1 :
        (std::acos(-dip)+dip*std::sqrt(1-dip*dip))/std::numbers::pi;
    const double reach = std::sqrt(r*r*mu*mu+(limit-r)*(limit+r)) - r*mu;
    // Simpson integration at the actual direction, independent of the GPU
    // interpolation grid. This also supplies radiometry to the raster path.
    constexpr int steps = 192;
    glm::dvec3 columns(0);
    for (int i = 0; i <= steps; ++i) {
        const double t = reach * i / steps;
        const double h = std::max(0.0,std::sqrt(r*r + t*(2*r*mu+t))-planetRadiusKm);
        const double weight = (i == 0 || i == steps) ? 1.0 : ((i & 1) ? 4.0 : 2.0);
        columns += weight * glm::dvec3(std::exp(-h/8),std::exp(-h/1.2),std::max(0.0,1.0-std::abs(h-25)/15));
    }
    columns *= reach/(3*steps);
    const auto depth = glm::dvec3(rayleighPerKm)*columns.x + miePerKm*air.aerosol*columns.y +
                       glm::dvec3(ozonePerKm)*(columns.z*air.ozone/300);
    const glm::vec3 transmittance = glm::vec3(glm::exp(-depth)*fraction);
    const auto color = source*transmittance;
    const float relative = glm::dot(color,weights);
    return {transmittance,relative > 1e-12f ? color/relative : source,relative*air.sourceLux};
}
} // namespace cosmic
