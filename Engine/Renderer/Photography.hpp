#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace cosmic {

// Radius is always that of a circular pupil with the same area. X points
// right and Y down in the sensor image. Positive angles turn clockwise.
struct Iris {
    uint32_t blades{}; // 0 selects a circle
    float rotation{};  // radians to the first vertex
    float aspect = 1;  // width / height of the area-preserving stretch

    bool operator==(const Iris&) const = default;
    void validate() const {
        if ((blades && (blades < 3 || blades > 16)) || !(aspect >= 0.5f && aspect <= 2.f) ||
            !std::isfinite(rotation))
            throw std::invalid_argument("Use a circular iris or 3..16 blades, aspect 0.5..2 and finite rotation");
    }
    float circumradius() const {
        if (!blades) return 1;
        const float arc = 2*std::numbers::pi_v<float>/blades;
        return std::sqrt(arc / std::sin(arc));
    }
};

// An explicit path-traced exposure can span several independent scene
// evaluations. Indices start at zero and must be submitted in order.
struct ExposureSlice {
    uint64_t image{};
    uint32_t index{}, count{1};

    void validate() const {
        if (index >= count || count > 65536)
            throw std::invalid_argument("Invalid shutter slice index or count");
    }
    bool follows(const ExposureSlice& prior) const {
        return index > 0 && image == prior.image && count == prior.count && index-1 == prior.index;
    }
    bool last() const { return index+1 == count; }

    double midpoint(double open, double close) const {
        validate();
        if (!(std::isfinite(open) && std::isfinite(close) && open <= close))
            throw std::invalid_argument("Invalid shutter interval");
        return std::lerp(open,close,(index+0.5)/count);
    }
};

// Distances are in meters, angles in radians. A virtual film gate fixes
// the vertical field of view. Its width follows the render target aspect.
namespace photography {

inline void validate(float radius, float focus, const Iris& iris) {
    iris.validate();
    if (!(radius >= 0 && radius <= 0.1f && focus >= 0.05f && focus <= 10000.f))
        throw std::invalid_argument("Focus must be 0.05..10000 meters, aperture radius 0..100 mm");
}

inline float ev100(float fNumber, float seconds, float iso) {
    if (!(fNumber >= 0.5f && fNumber <= 128.f && seconds >= 1e-6f && seconds <= 60.f &&
          iso >= 1 && iso <= 1e6f))
        throw std::invalid_argument("Use f/0.5..128, a shutter time of 1 microsecond to 60 seconds and ISO 1..1000000");
    return std::log2(fNumber*fNumber*100.f/(seconds*iso));
}

inline float verticalFov(float sensorHeight, float focalLength, float focus) {
    if (!(sensorHeight > 0 && focalLength > 0 && focalLength < focus && std::isfinite(sensorHeight)))
        throw std::invalid_argument("A real image requires positive dimensions and focus beyond the focal length");
    // 1/f = 1/s + 1/v. The image distance v increases at close focus.
    return 2*std::atan(0.5f*sensorHeight*(1/focalLength - 1/focus));
}

inline float focalLength(float sensorHeight, float fov, float focus) {
    if (!(sensorHeight > 0 && std::isfinite(sensorHeight) && fov > 0 && fov < std::numbers::pi_v<float> && focus > 0))
        throw std::invalid_argument("Invalid film gate, field angle or focus distance");
    return 1 / (2*std::tan(0.5f*fov)/sensorHeight + 1/focus);
}

// A pupil offset p casts a point at view-space depth z onto the sensor at
// pinholeUV + p * (1/focus - 1/z) / (2*tan(fov/2)), in image heights.
inline float pupilScale(float radius, float fov, float pixels) {
    return radius*pixels/(2*std::tan(0.5f*fov));
}

inline float circleOfConfusion(float radius, float focus, float fov, float pixels, float z) {
    return pupilScale(radius,fov,pixels)*(1/focus - 1/z);
}
} // namespace photography
} // namespace cosmic
