#pragma once

#include <Core/Projection.hpp>
#include <glm/glm.hpp>

#include <optional>

namespace cosmic {

struct CameraPose {
    glm::vec3 eye{};
    glm::vec3 target{};
    float verticalFovRadians{};
    // May carry roll. For a vertical sight line choose a horizontal up axis.
    glm::vec3 up{0,1,0};
    CameraProjection projection{};
    bool valid() const;
};

struct ScreenPoint {
    glm::vec2 uv;       // top-left origin, pixel centers at (pixel + 0.5) / extent
    float depth;        // positive distance along the optical axis, in meters
};

// A stable, unjittered camera for gameplay, picking and tools.
// Projection routines share the same orientation and clip distances as the
// renderer. Subpixel jitter remains private to temporal reconstruction.
class CameraFrame {
public:
    // Legacy defaults. Use nearClip()/farClip() for a particular view.
    static constexpr float nearPlane = CameraProjection{}.nearClip, farPlane = CameraProjection{}.farClip;
    float nearClip() const { return range.nearClip; }
    float farClip() const { return range.farClip; }
    CameraFrame(const CameraPose& pose, float aspect, float orthographicHeight = 0);
    bool orthographic() const { return halfHeight != 0; }
    const glm::mat4& worldToView() const { return view; }
    glm::mat4 viewProjection(bool reverseZ) const;
    // Outside the lateral frustum the returned UV can be outside [0,1].
    // Depth outside the near and far planes returns no point.
    std::optional<ScreenPoint> project(glm::vec3 world) const;
    glm::vec3 unproject(ScreenPoint point) const;
    glm::vec3 ray(glm::vec2 uv) const;

private:
    glm::vec3 imageVector(glm::vec2 uv) const;
    glm::mat4 view;
    glm::vec3 eye, right, down, forward;
    CameraProjection range;
    float fov, aspect, tangent, halfHeight;
};

} // namespace cosmic
