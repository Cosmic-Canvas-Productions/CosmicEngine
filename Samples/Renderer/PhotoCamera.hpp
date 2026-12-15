#pragma once

#include <Renderer/Renderer.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace sponza {

// The gate and lens can follow a shot's angular framing or impose a fixed
// focal length. Keep physical exposure independent of iris shape and focus.
struct PhotoCamera {
    float sensorMm = 24;
    std::optional<float> focalMm, fNumber, shutter, iso, angle;
    float apertureMm{}, focus = 5, endFocus{}, pullSeconds{};
    cosmic::Iris iris{};

    bool movingExposure() const { return shutter.has_value() || angle.value_or(0) > 0; }

    float shutterFraction(float frameTime) const {
        return shutter ? std::min(1.f,*shutter/std::max(frameTime,1e-6f)) : angle.value_or(0)/360.f;
    }

    bool finitePupil() const { return apertureMm != 0 || fNumber.has_value(); }

    void configure(std::optional<float>& ev, std::optional<float>& fov) const {
        using namespace cosmic::photography;
        if (!(sensorMm > 0 && sensorMm <= 250))
            throw std::invalid_argument("Sensor height must be positive and at most 250 mm");
        if (fNumber && apertureMm != 0)
            throw std::invalid_argument("Choose an f-stop or an aperture radius");
        if (focalMm && fov)
            throw std::invalid_argument("Choose --focal-mm or --fov");
        if (angle && (shutter || *angle < 0 || *angle > 360))
            throw std::invalid_argument("Choose a shutter angle of 0..360 degrees or an exposure duration");
        if (shutter || iso) {
            if (ev || !fNumber)
                throw std::invalid_argument("Shutter and ISO require --f-stop and determine EV100");
            ev = ev100(*fNumber,shutter.value_or(1.f/125),iso.value_or(100));
        } else if (fNumber) {
            (void)ev100(*fNumber,1.f/125,100);
        }
        validate(apertureMm*0.001f,focus,iris);
        if (pullSeconds != 0) validate(apertureMm*0.001f,endFocus,iris);
        if (focalMm) {
            auto verticalDegrees = [&](float distance) {
                float degrees = glm::degrees(verticalFov(sensorMm*0.001f,*focalMm*0.001f,distance));
                if (degrees < 5 || degrees > 135)
                    throw std::invalid_argument("This lens and focus need a field angle outside 5..135 degrees");
                return degrees;
            };
            fov = verticalDegrees(focus);
            if (pullSeconds != 0) (void)verticalDegrees(endFocus);
            if (fNumber) validate(*focalMm*0.0005f / *fNumber,focus,iris);
        }
    }

    void apply(cosmic::View& view, float seconds) const {
        using namespace cosmic::photography;
        float distance = focus;
        if (pullSeconds > 0) {
            float t = std::clamp(seconds/pullSeconds,0.f,1.f);
            // Interpolate optical power, so the signed blur diameter has
            // a smooth velocity even when racking to a very distant wall.
            distance = t == 1 ? endFocus : t == 0 ? focus :
                1/std::lerp(1/focus,1/endFocus,t*t*(3-2*t));
        }
        view.focusDistance = distance;
        if (focalMm)
            view.verticalFovRadians = verticalFov(sensorMm*0.001f,*focalMm*0.001f,distance);
        view.apertureRadius = apertureMm*0.001f;
        if (fNumber) {
            float focal = focalLength(sensorMm*0.001f,view.verticalFovRadians,distance);
            view.apertureRadius = focal/(2 * *fNumber);
        }
        view.iris = iris;
        view.shutter.fraction = shutterFraction(view.deltaSeconds);
    }
};

} // namespace sponza
