#pragma once

#include <cmath>
#include <numbers>

namespace cosmic {

// Distances are measured along the camera's forward axis in world units.
// A positive height selects a parallel projection. A positive authored
// aspect preserves the whole gate when a target is narrower or wider.
struct CameraProjection {
    float nearClip = .05f;
    float farClip = 150.f;
    float orthographicHeight{};
    float aspectRatio{};

    bool operator==(const CameraProjection&) const = default;
    bool valid(float verticalFovRadians) const noexcept {
        if (!(verticalFovRadians > 0 && verticalFovRadians < std::numbers::pi_v<float> &&
              orthographicHeight >= 0 && std::isfinite(orthographicHeight) &&
              aspectRatio >= 0 && std::isfinite(aspectRatio) &&
              nearClip >= 0 && farClip > nearClip && std::isfinite(farClip))) return false;
        // The inverse, normalized frustum planes and light-slice endpoints
        // must all be representable before a pose can enter a scene.
        const float focal = 2.f/verticalFovRadians;
        if (!std::isfinite(focal*focal) || !std::isfinite(1.f/(farClip-nearClip))) return false;
        if (orthographicHeight > 0) return std::isfinite(2.f/orthographicHeight);
        return nearClip > 0 && std::isfinite(farClip/nearClip) &&
               std::isfinite(farClip*nearClip/(farClip-nearClip)) && std::isfinite(1.f/nearClip);
    }
};

} // namespace cosmic
