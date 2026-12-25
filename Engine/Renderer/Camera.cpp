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
    if (!projection.valid(verticalFovRadians)) return false;
    const auto d = target-eye;
    const auto d2 = glm::dot(d,d), up2 = glm::dot(up,up);
    if (!(d2 > 1e-20f && up2 > 1e-20f && std::isfinite(d2) && std::isfinite(up2))) return false;
    const auto axis = glm::cross(d/std::sqrt(d2),up/std::sqrt(up2));
    return glm::dot(axis,axis) > 1e-12f && finite(eye);
}

CameraFrame::CameraFrame(const CameraPose& pose, float ratio, float orthographicHeight)
    : eye(pose.eye), range(pose.projection), fov(pose.verticalFovRadians), aspect(ratio) {
    if (orthographicHeight != 0) {
        if (!(orthographicHeight>0 && std::isfinite(orthographicHeight)))
            throw std::invalid_argument("Invalid orthographic height");
        range.orthographicHeight = orthographicHeight;
    }
    if (!pose.valid() || !range.valid(fov))
        throw std::invalid_argument("Invalid camera pose, projection or up vector");
    if (!(aspect>0 && std::isfinite(aspect))) throw std::invalid_argument("Invalid camera aspect");
    tangent = std::tan(.5f*fov);
    // Keep both authored half-extents visible. Extra space is distributed
    // symmetrically on the unconstrained axis, with no aspect distortion.
    const float fit = range.aspectRatio > aspect ? range.aspectRatio/aspect : 1.f;
    halfHeight = range.orthographicHeight*(.5f*fit);
    tangent *= fit;
    if (!(aspect > 0 && std::isfinite(1.f/tangent) && std::isfinite(aspect*tangent) &&
          std::isfinite(1.f/(aspect*tangent)))) throw std::invalid_argument("Invalid perspective camera aspect or scale");
    if (range.orthographicHeight != 0 && !(halfHeight > 0 && std::isfinite(aspect*halfHeight) &&
        std::isfinite(1.f/halfHeight) && std::isfinite(1.f/(aspect*halfHeight))))
        throw std::invalid_argument("Invalid orthographic height");
    view = glm::lookAt(eye,pose.target,pose.up);
    for (int i = 0; i < 4; ++i)
        if (!finite(glm::vec3(view[i]))) throw std::invalid_argument("Invalid camera pose matrix");
    const auto rows = glm::transpose(view);
    right = glm::vec3(rows[0]);
    down = -glm::vec3(rows[1]);
    forward = -glm::vec3(rows[2]);
}

glm::mat4 CameraFrame::viewProjection(bool reverseZ) const {
    const auto z0 = reverseZ ? farClip() : nearClip(), z1 = reverseZ ? nearClip() : farClip();
    auto projection = orthographic() ?
        glm::ortho(-aspect*halfHeight,aspect*halfHeight,-halfHeight,halfHeight,z0,z1) :
        glm::perspective(fov,aspect,z0,z1);
    // Use the fitted half-height directly. Converting a very wide
    // fitted gate to a float angle and back can round to pi.
    if (!orthographic()) {
        projection[0][0]=1.f/(aspect*tangent);
        projection[1][1]=1.f/tangent;
    }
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
    if (!(z >= nearClip() && z <= farClip()) || !finite(v)) return {};
    glm::vec2 xy{glm::dot(right,v)/aspect,glm::dot(down,v)};
    auto uv = xy*(.5f/(orthographic() ? halfHeight : tangent*z))+.5f;
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return {};
    return ScreenPoint{uv,z};
}

glm::vec3 CameraFrame::imageVector(glm::vec2 uv) const {
    const auto ndc = 2.f*uv-1.f;
    const auto offset = right*(aspect*ndc.x)+down*ndc.y;
    const auto v = orthographic() ? offset*halfHeight : forward+offset*tangent;
    if (!std::isfinite(glm::dot(v,v))) throw std::invalid_argument("Invalid camera image coordinate");
    return v;
}

glm::vec3 CameraFrame::ray(glm::vec2 uv) const {
    const auto v = imageVector(uv);
    return orthographic() ? forward : glm::normalize(v);
}

glm::vec3 CameraFrame::unproject(ScreenPoint point) const {
    if (!((point.depth > 0 || (point.depth == 0 && orthographic())) && std::isfinite(point.depth))) throw std::invalid_argument("Invalid camera depth");
    const auto v = imageVector(point.uv);
    const auto world = orthographic() ? eye+v+forward*point.depth : eye+v*point.depth;
    if (!finite(world)) throw std::invalid_argument("Unprojected coordinate exceeds camera range");
    return world;
}

} // namespace cosmic
