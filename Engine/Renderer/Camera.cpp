#include "Camera.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace cosmic {
namespace {
bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

bool CameraPose::valid() const {
    if (!(verticalFovRadians > 0 && verticalFovRadians < std::numbers::pi_v<float>)) return false;
    // The projected frustum is normalized in float. Even if the focal
    // length itself fits, its squared length must also be representable.
    const auto focal = 2.f/verticalFovRadians;
    if (!std::isfinite(focal*focal)) return false;
    const auto d = target-eye;
    const auto d2 = glm::dot(d,d), up2 = glm::dot(up,up);
    if (!(d2 > 1e-20f && up2 > 1e-20f && std::isfinite(d2) && std::isfinite(up2))) return false;
    const auto axis = glm::cross(d/std::sqrt(d2),up/std::sqrt(up2));
    return glm::dot(axis,axis) > 1e-12f && finite(eye);
}

CameraFrame::CameraFrame(const CameraPose& pose, float ratio)
    : eye(pose.eye), fov(pose.verticalFovRadians), aspect(ratio) {
    if (!pose.valid()) throw std::invalid_argument("Invalid camera pose, field of view or up vector");
    tangent = std::tan(.5f*fov);
    if (!(aspect > 0 && std::isfinite(1.f/tangent) && std::isfinite(aspect*tangent) &&
          std::isfinite(1.f/(aspect*tangent)))) throw std::invalid_argument("Invalid perspective camera aspect or scale");
    view = glm::lookAt(eye,pose.target,pose.up);
    for (int i = 0; i < 4; ++i)
        if (!finite(glm::vec3(view[i]))) throw std::invalid_argument("Invalid camera pose matrix");
    const auto rows = glm::transpose(view);
    right = glm::vec3(rows[0]);
    down = -glm::vec3(rows[1]);
    forward = -glm::vec3(rows[2]);
}

glm::mat4 CameraFrame::viewProjection(bool reverseZ) const {
    auto projection = glm::perspective(fov, aspect, reverseZ ? farPlane : nearPlane, reverseZ ? nearPlane : farPlane);
    projection[1][1] *= -1;
    const auto matrix = projection*view;
    for (int i = 0; i < 4; ++i)
        if (!finite(glm::vec3(matrix[i])) || !std::isfinite(matrix[i].w))
            throw std::invalid_argument("Invalid camera projection");
    return matrix;
}

std::optional<ScreenPoint> CameraFrame::project(glm::vec3 world) const {
    auto v = world-eye;
    const float z = glm::dot(forward,v);
    if (!(z >= nearPlane && z <= farPlane) || !finite(v)) return {};
    glm::vec2 xy{glm::dot(right,v)/aspect,glm::dot(down,v)};
    auto uv = xy*(.5f/(tangent*z))+.5f;
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return {};
    return ScreenPoint{uv,z};
}

glm::vec3 CameraFrame::imageVector(glm::vec2 uv) const {
    const auto ndc = 2.f*uv-1.f;
    const auto v = forward + (right*(aspect*ndc.x)+down*ndc.y)*tangent;
    if (!std::isfinite(glm::dot(v,v))) throw std::invalid_argument("Invalid camera image coordinate");
    return v;
}

glm::vec3 CameraFrame::ray(glm::vec2 uv) const {
    return glm::normalize(imageVector(uv));
}

glm::vec3 CameraFrame::unproject(ScreenPoint point) const {
    if (!(point.depth > 0 && std::isfinite(point.depth))) throw std::invalid_argument("Invalid camera depth");
    const auto world = eye+imageVector(point.uv)*point.depth;
    if (!finite(world)) throw std::invalid_argument("Unprojected coordinate exceeds camera range");
    return world;
}

} // namespace cosmic
