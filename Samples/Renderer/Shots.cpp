#include "Shots.hpp"
#include <Core/Paths.hpp>
#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace {
struct Shot {
    glm::vec3 start, arc, end;
    glm::vec3 firstTarget, lastTarget;
    float fov;
};

// Six-second quadratic dollies in the FBX's Y-up, meter-scale space. Each
// shot starts on a hard cut. Avoid easing to a stop before the next cut.
constexpr Shot shots[]{
    {{10.45f,1.35f,-0.65f}, {6.1f,1.14f,-0.95f}, {1.8f,1.88f,0.26f},
     {-4.0f,2.7f,0.15f}, {-6.55f,4.35f,0.2f}, 60},
    {{7.0f,1.32f,-4.88f}, {3.5f,1.64f,-5.24f}, {-1.4f,1.76f,-4.78f},
     {1.3f,1.95f,0.35f}, {-5.6f,2.45f,-1.15f}, 54},
    {{3.25f,3.55f,-3.96f}, {2.2f,3.85f,-3.41f}, {1.1f,4.14f,-3.84f},
     {2.25f,4.18f,-4.8f}, {2.12f,4.11f,-4.8f}, 40},
    {{-6.46f,7.27f,4.92f}, {-1.55f,7.55f,4.8f}, {2.64f,7.22f,4.2f},
     {-1.9f,4.5f,-3.2f}, {4.65f,3.9f,-2.8f}, 56},
    {{-6.84f,8.42f,1.64f}, {-4.0f,5.25f,0.64f}, {-0.1f,1.0f,-1.3f},
     {6.0f,2.15f,-1.45f}, {9.1f,3.92f,0.76f}, 61}
};
static_assert(std::size(shots) == CameraTrack::shotCount);

FlyCamera look(glm::vec3 eye, glm::vec3 target, float fov) {
    auto offset = target - eye;
    if (glm::length(glm::vec2(offset.x, offset.z)) < 0.001f || glm::length(offset) > 1e5f)
        throw std::invalid_argument("Camera target must have a horizontal offset from the eye");
    FlyCamera result;
    result.eye = eye;
    result.yaw = std::atan2(offset.z, -offset.x);
    result.pitch = std::atan2(offset.y, glm::length(glm::vec2(offset.x, offset.z)));
    result.fov = fov;
    return result;
}
}

CameraTrack::Time CameraTrack::exposure(const cosmic::ExposureSlice& slice, double fraction,
                                       std::optional<double> sceneCenter, bool animated) const {
    // All parts of one path see the same instant, including the shadow
    // casters. Redistribute strata inside a shot when the shutter would
    // reach across a cut or before the simulation starts.
    if (!fps || !(fraction >= 0 && fraction <= 1))
        throw std::invalid_argument("Invalid shutter duration");
    const double t = double(slice.image) / fps;
    double center = startSeconds.value_or(0) + (play ? t : 0);
    const double scene = sceneCenter.value_or(startSeconds.value_or(0) + t);
    double close = fraction/(2*fps), open = -close;
    if (play || startSeconds) {
        const double boundary = std::round(center/shotSeconds)*shotSeconds;
        if (std::abs(center-boundary) < 1e-12*shotSeconds) center = boundary;
        const double start = std::floor(center/shotSeconds)*shotSeconds;
        open = std::max(open,start-center);
        close = std::min(close,start+shotSeconds-center);
    }
    if (animated) open = std::max(open,-scene);
    const double dt = slice.midpoint(open,close);
    return {t+dt,center+dt,scene+dt};
}

bool CameraTrack::configured() const {
    return play || startSeconds || eye || target || verticalDegrees;
}

void CameraTrack::validate() const {
    if (eye.has_value() != target.has_value() || (eye && (play || startSeconds)))
        throw std::invalid_argument("Use --eye X Y Z with --target X Y Z, or choose the tour");
    if (verticalDegrees && (*verticalDegrees < 5 || *verticalDegrees > 135))
        throw std::invalid_argument("Vertical --fov must be 5..135 degrees");
    if (startSeconds && (*startSeconds < 0 || *startSeconds > 86400))
        throw std::invalid_argument("--at must be 0..86400 seconds");
    if (eye) (void)look(*eye, *target, 70);
}

FlyCamera CameraTrack::camera(int preset) const {
    if (eye) return look(*eye, *target, verticalDegrees.value_or(70));
    auto result = FlyCamera::preset(preset);
    if (startSeconds || play) sample(startSeconds.value_or(0), result);
    if (verticalDegrees) result.fov = *verticalDegrees;
    return result;
}

int CameraTrack::sample(double seconds, FlyCamera& camera) const {
    double shot = seconds / shotSeconds;
    // Keep an exact frame boundary stable after decimal CLI time input
    // and addition of a fractional frame step.
    const double boundary = std::round(shot);
    if (std::abs(shot-boundary) < 1e-12) shot = boundary;
    int index = int(std::floor(shot)) % shotCount;
    float t = float(shot - std::floor(shot));
    const auto& s = shots[index];
    auto a = glm::mix(s.start, s.arc, t);
    auto b = glm::mix(s.arc, s.end, t);
    camera = look(glm::mix(a, b, t), glm::mix(s.firstTarget, s.lastTarget, t), verticalDegrees.value_or(s.fov));
    return index;
}

std::string framePath(const std::filesystem::path& directory, unsigned index, bool linear) {
    auto path = directory / std::format("frame-{:06}.{}",index,linear ? "exr" : "png");
    if (std::filesystem::exists(path)) throw std::runtime_error("Sequence frame exists " + cosmic::pathToUtf8(path));
    return cosmic::pathToUtf8(path);
}
