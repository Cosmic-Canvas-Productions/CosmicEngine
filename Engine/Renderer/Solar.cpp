#include "Solar.hpp"

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace cosmic {
namespace {
constexpr double pi = std::numbers::pi;
double radians(double angle) { return std::remainder(angle,360.) * (pi/180.); }
} // namespace

SolarPosition solarPosition(SolarTime time, SolarSite site) {
    using namespace std::chrono;
    constexpr auto epoch = sys_days{year{2000}/January/1} + hours{12};
    const double d = duration<double,std::ratio<86400>>(time-epoch).count();
    if (!(std::abs(site.latitude) <= 90 && std::abs(site.longitude) <= 180 &&
          std::isfinite(site.north) && std::isfinite(d) && std::abs(d) <= 3660000.))
        throw std::invalid_argument("Invalid solar observer or UTC time");

    // US Naval Observatory, approximate solar coordinates relative to
    // J2000.0. All the intermediate angles below are in radians.
    const double anomaly = radians(357.529 + 0.98560028*d);
    const double longitude = radians(280.459 + 0.98564736*d + 1.915*std::sin(anomaly)
                                     + 0.020*std::sin(2*anomaly));
    const double obliquity = radians(23.439 - 0.00000036*d);
    const double declination = std::asin(std::sin(obliquity)*std::sin(longitude));
    const double ascension = std::atan2(std::cos(obliquity)*std::sin(longitude),std::cos(longitude));
    const double distance = 1.00014 - 0.01671*std::cos(anomaly) - 0.00014*std::cos(2*anomaly);

    // Approximate Greenwich apparent sidereal time, using UTC for UT1.
    const double meanHours = std::remainder(18.697375 + 24.065709824279*d,24.);
    const double node = radians(125.04 - 0.052954*d);
    const double meanSun = radians(280.47 + 0.98565*d);
    const double nutation = -0.000319*std::sin(node) - 0.000024*std::sin(2*meanSun);
    const double apparent = meanHours + nutation * std::cos(radians(23.4393 - 0.0000004*d));
    const double hour = radians(15.*apparent + site.longitude) - ascension;

    // Project the equatorial vector directly into the local horizontal
    // frame. This stays well conditioned at both poles and at the zenith.
    const double latitude = radians(site.latitude);
    const double parallel = std::cos(declination)*std::cos(hour);
    const double east = -std::cos(declination)*std::sin(hour);
    const double north = std::sin(declination)*std::cos(latitude) - parallel*std::sin(latitude);
    const double up = std::sin(declination)*std::sin(latitude) + parallel*std::cos(latitude);
    const double orientation = radians(site.north);
    const double c = std::cos(orientation), s = std::sin(orientation);
    const double azimuth = std::atan2(east,north);
    return {{c*north - s*east, up, s*north + c*east},
            std::atan2(up,std::hypot(east,north)), azimuth < 0 ? azimuth + 2*pi : azimuth,
            radians(0.2666/distance), distance};
}
} // namespace cosmic
