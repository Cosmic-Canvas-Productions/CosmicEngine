#include "Lighting.hpp"
#include "Emitters.hpp"
#include "RenderScene.hpp"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace cosmic {
namespace {
constexpr float nearPlane = CameraFrame::nearPlane, farPlane = CameraFrame::farPlane;
bool finite(glm::vec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

constexpr glm::vec3 observer{0.2126f, 0.7152f, 0.0722f};
glm::vec3 unitColor(glm::vec3 color) {
    const auto y = glm::dot(color, observer);
    if (!finite(color) || glm::any(glm::lessThan(color, glm::vec3(0))) || !(y > 1e-8f && std::isfinite(y)))
        throw std::invalid_argument("Expected nonnegative light color with positive luminance");
    return color / y;
}

glm::vec3 lightAxis(glm::vec3 value) {
    const float d = glm::dot(value, value);
    if (!(d > 1e-12f && std::isfinite(d))) throw std::invalid_argument("Invalid light direction");
    return value / std::sqrt(d);
}
} // namespace

namespace {
// 1-cos(a) written without loss of precision near zero. The same
// half squared chord is used for directions in the lighting shaders.
float capHeight(float angle) {
    const float s = std::sin(.5f*angle);
    return 2*s*s;
}

struct BeamShape {
    glm::vec3 axis;
    float outer, scale, solidAngle;

    explicit BeamShape(SpotCone cone) {
        if (!(cone.inner >= 0 && cone.inner < cone.outer && cone.outer <= glm::half_pi<float>()))
            throw std::invalid_argument("Expected spotlight half angles 0 <= inner < outer <= pi/2");
        axis = lightAxis(cone.direction);
        const float inner = capHeight(cone.inner);
        outer = capHeight(cone.outer);
        scale = 1.f/(outer-inner);
        if (!(scale > 0 && std::isfinite(scale)))
            throw std::invalid_argument("Spotlight falloff is below floating point precision");
        // Integral of the unit plateau followed by a quadratic in cos(theta).
        solidAngle = glm::two_pi<float>()*(inner+(outer-inner)/3);
    }
};
} // namespace

float spotResponse(SpotCone cone, glm::vec3 outgoing) {
    const BeamShape beam(cone);
    const auto chord = lightAxis(outgoing)-beam.axis;
    const auto x = std::clamp((beam.outer-.5f*glm::dot(chord,chord))*beam.scale,0.f,1.f);
    return x*x;
}

PointLight spotLight(glm::vec3 position, SpotCone cone, float lumens, glm::vec3 color,
                     float range, float sourceRadius) {
    const BeamShape beam(cone);
    if (!finite(position) || !(sourceRadius >= .001f && range >= sourceRadius && range <= 1e5f) ||
        !(lumens >= 0 && std::isfinite(lumens)))
        throw std::invalid_argument("Invalid spotlight position, radius, range or luminous flux");
    const auto intensity = unitColor(color)*(lumens/beam.solidAngle);
    if (!finite(intensity)) throw std::invalid_argument("Spotlight candela exceeds floating point range");
    return {position,range,intensity,sourceRadius,{},cone};
}

glm::vec3 blackbody(float kelvin) {
    if (!(kelvin >= 1667 && kelvin <= 25000))
        throw std::invalid_argument("Blackbody temperature must be 1667..25000 K");
    // Kang et al. (2002), fitted CIE xy chromaticity. Convert xyY to
    // linear Rec.709, then project very warm, out-of-gamut blues to zero.
    const double t = 1000.0 / kelvin;
    const double x = kelvin <= 4000 ?
        ((-0.2661239*t - 0.2343589)*t + 0.8776956)*t + 0.179910 :
        ((-3.0258469*t + 2.1070379)*t + 0.2226347)*t + 0.240390;
    const double y = kelvin <= 2222 ? ((-1.1063814*x - 1.34811020)*x + 2.18555832)*x - 0.20219683 :
                     kelvin <= 4000 ? ((-0.9549476*x - 1.37418593)*x + 2.09137015)*x - 0.16748867 :
                                      ((3.081758*x - 5.8733867)*x + 3.75112997)*x - 0.37001483;
    const double X = x / y, Z = (1 - x - y) / y;
    const glm::vec3 rgb{float(3.240970*X - 1.537383 - 0.498611*Z),
                        float(-0.969244*X + 1.875968 + 0.041555*Z),
                        float(0.055630*X - 0.203977 + 1.056972*Z)};
    return unitColor(glm::max(rgb, glm::vec3(0)));
}

glm::vec3 sunDirection(float azimuth, float elevation) {
    if (!std::isfinite(azimuth) || !(std::abs(elevation) <= glm::half_pi<float>()))
        throw std::invalid_argument("Invalid solar angles");
    return {std::cos(elevation) * std::cos(azimuth), std::sin(elevation),
            std::cos(elevation) * std::sin(azimuth)};
}

glm::mat4 sunProjection(RenderScene& scene, glm::vec3 direction) {
    // Fit the static shadow map to all caster bounds. A camera move must
    // never invalidate it. Switch the reference axis near the poles.
    const glm::vec3 z = -lightAxis(direction);
    const auto axis = std::abs(z.x) < 0.99f ? glm::vec3(1,0,0) : glm::vec3(0,0,1);
    const glm::vec3 x = glm::normalize(glm::cross(z, axis)), y = glm::cross(x, z);
    const glm::mat3 basis = glm::transpose(glm::mat3(x, y, z));
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const auto& draw : scene.draws()) {
        if (draw.hidden || !draw.castShadow) continue;
        const auto& transform = scene.records()[draw.instanceSlot].world;
        const auto box = scene.primitive(draw.primitiveIndex).bounds;
        const auto center = basis * glm::vec3(transform * glm::vec4(0.5f * (box.lower + box.upper), 1));
        const auto r = (box.upper - box.lower) * 0.5f;
        const auto m = basis * glm::mat3(transform);
        const auto extent = glm::abs(m[0])*r.x + glm::abs(m[1])*r.y + glm::abs(m[2])*r.z;
        lo = glm::min(lo, center - extent);
        hi = glm::max(hi, center + extent);
    }
    if (lo.x > hi.x) return glm::mat4(1);
    const auto scale = glm::vec3(2, 2, 1) / (hi - lo + 0.25f);
    glm::mat4 result(basis);
    for (int i = 0; i < 3; ++i) result[i] *= glm::vec4(scale, 1);
    result[3] = glm::vec4(glm::vec3(0,0,0.5f) - scale * (lo + hi) * 0.5f, 1);
    return result;
}

bool LightState::matches(const Lighting& illumination) const {
    return std::ranges::equal(illumination.points,local) && matchesEnvironment(illumination);
}

bool LightState::matchesEnvironment(const Lighting& illumination) const {
    return daylight == illumination.daylight && film == illumination.film &&
        emitterScene == illumination.emitterScene &&
        powers == glm::vec3(illumination.sunLux, illumination.skyLux, illumination.emissionScale) &&
        std::ranges::equal(illumination.triangles, triangles);
}

bool LightState::tracks(const Lighting& illumination, uint64_t* moved) const {
    if (moved) *moved = 0;
    const auto& layer = daylight.atmosphere.clouds;
    const bool wind = layer.moving && layer.coverage > 0;
    const bool solar = daylight.moving && daylight.atmosphere.enabled;
    auto aligned = illumination;
    auto& next = aligned.daylight;
    if (wind) {
        const auto delta = next.atmosphere.clouds.offset - layer.offset;
        if (glm::dot(delta,delta) > CloudLayer::stepLimit * CloudLayer::stepLimit) return false;
        next.atmosphere.clouds.offset = layer.offset;
    }
    if (solar) {
        // A step of at most a quarter degree covers about a minute of
        // daylight. Reject profile edits and abrupt radiometric changes.
        const float arc = glm::length(lightAxis(next.direction) - lightAxis(daylight.direction));
        const auto& air = daylight.atmosphere;
        if (arc > glm::radians(0.25f) ||
            std::abs(next.angularRadius-daylight.angularRadius) > 0.001f*daylight.angularRadius ||
            std::abs(next.atmosphere.sourceLux-air.sourceLux) > 0.001f*air.sourceLux ||
            std::abs(aligned.sunLux-powers.x) > 30.f + 0.1f*std::max(aligned.sunLux,powers.x))
            return false;
        next.direction = daylight.direction;
        next.angularRadius = daylight.angularRadius;
        next.atmosphere.sourceLux = air.sourceLux;
        if (!air.overrideSun) aligned.sunLux = powers.x;
    }
    if (aligned.points.size() != local.size() || local.size() > LightGrid::capacity) return false;
    uint64_t changed = 0;
    for (size_t i = 0; i < local.size(); ++i) {
        const auto& a = local[i];
        const auto& b = aligned.points[i];
        if (a == b) continue;
        // Only explicitly mobile analytical sources with unchanged identity,
        // support and power. Large translations and turns are edits.
        if (!a.moving || !b.moving || a.mesh.count || b.mesh.count || a.mesh != b.mesh ||
            a.sourceRadius != b.sourceRadius || a.range != b.range || a.intensity != b.intensity ||
            a.spot.outer != b.spot.outer || a.spot.inner != b.spot.inner ||
            !(glm::distance(a.position,b.position) <= std::min(.75f,.125f*a.range)))
            return false;
        if (a.spot.outer > 0) {
            const auto travel = glm::distance(lightAxis(a.spot.direction),lightAxis(b.spot.direction));
            if (travel > std::min(.16f,.4f*a.spot.outer)) return false;
        }
        changed |= uint64_t(1) << i;
    }
    if (!matchesEnvironment(aligned)) return false;
    if (moved) *moved = changed;
    return true;
}

float LightState::solarTravel(const Daylight& next) const {
    // At small angles a chord is accurate even when the float dot product
    // of two sun directions rounds to one.
    if (!next.moving || next.direction == daylight.direction) return 0.f;
    return glm::length(lightAxis(next.direction) - lightAxis(daylight.direction)) / next.angularRadius;
}

void LightState::assign(const Lighting& illumination) {
    daylight = illumination.daylight;
    film = illumination.film;
    emitterScene = illumination.emitterScene;
    powers = {illumination.sunLux, illumination.skyLux, illumination.emissionScale};
    local.assign(illumination.points.begin(), illumination.points.end());
    triangles.assign(illumination.triangles.begin(),illumination.triangles.end());
}

void LightGrid::movement(const LightState& previous, uint64_t changed) {
    moving.x = uint32_t(changed);
    moving.y = uint32_t(changed >> 32);
    while (changed) {
        const auto i = std::countr_zero(changed);
        changed &= changed-1;
        const auto& old = previous.local.at(i);
        auto& m = points[i].mesh;
        // A cone and a mesh guide never share a source. Use the spare
        // terms to reconstruct the incident light support one view ago.
        m.guide.z = {old.position,old.range};
        if (old.spot.outer > 0) m.guide.offset = {lightAxis(old.spot.direction),capHeight(old.spot.outer)};
    }
}

void LightGrid::build(const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
                      FilmCache* films) {
    std::optional<FilmCache> temporary;
    if (!films) films = &temporary.emplace();
    film = films->update(lighting.film);
    moving = {0,0,uint32_t(lighting.emitterScene != 0),std::bit_cast<uint32_t>(films->meanReflection())};
    if (lighting.points.size() > capacity) throw std::length_error("At most 64 point lights per view");
    if (!(lighting.sunLux >= 0 && lighting.sunLux <= 1e6f && lighting.skyLux >= 0 && lighting.skyLux <= 1e6f &&
          lighting.emissionScale >= 0 && lighting.emissionScale <= 1000 &&
          lighting.ev100 >= -10 && lighting.ev100 <= 30 && std::abs(lighting.compensation) <= 16))
        throw std::invalid_argument("Invalid camera exposure or illuminance");

    const float scale = slices / std::log2(farPlane / nearPlane);
    photometry = {lighting.sunLux, lighting.skyLux, std::exp2(lighting.compensation - lighting.ev100) / 1.2f,
                  lighting.emissionScale};
    clusters = {width, height, scale, nearPlane};
    const auto& sun = lighting.daylight;
    if (!(sun.angularRadius >= 0.0001f && sun.angularRadius <= 0.2f) || !std::isfinite(sun.skyRotation))
        throw std::invalid_argument("Invalid solar radius or sky rotation");
    if (sun.moving && !sun.atmosphere.enabled)
        throw std::invalid_argument("Continuous sun motion requires the atmospheric sky");
    const auto sine = std::sin(sun.angularRadius);
    solar = {lightAxis(sun.direction), sine};
    solarColor = {unitColor(sun.color), sine*sine / (1 + std::cos(sun.angularRadius))};
    const auto tint = unitColor(sun.skyTint);
    // Keep horizontal illuminance fixed when grading the authored sky.
    const auto zenith = glm::max(glm::vec3(0), glm::vec3(sky.diffuse[0] + sky.diffuse[2] - sky.diffuse[8]));
    const float original = glm::dot(zenith, observer), graded = glm::dot(zenith*tint, observer);
    skyColor = {tint * (graded > 1e-9f ? original / graded : 1.f), 0};
    skyFrame = {std::cos(sun.skyRotation), std::sin(sun.skyRotation), float(lighting.points.size()), 0};
    diffuse = sky.diffuse;
    if (sun.atmosphere.enabled) {
        const auto& air = sun.atmosphere;
        const auto beam = solarBeam(air,std::clamp(solar.y,-1.f,1.f),sun.angularRadius);
        if (!air.overrideSun) photometry.x = beam.illuminance;
        if (!air.overrideSky) photometry.y = air.sourceLux;
        solarColor = {beam.tint,solarColor.w};
        // The procedural environment is in solar coordinates. Both the
        // diffuse harmonics and prefiltered reflection cube rotate together.
        const glm::vec2 along(solar.x,solar.z);
        const auto axis = glm::dot(along,along) > 1e-12f ? glm::normalize(along) : glm::vec2(1,0);
        const bool separateSun = sun.moving || (air.clouds.moving && air.clouds.coverage > 0);
        skyFrame = {axis,float(lighting.points.size()),separateSun ? 2.f : 1.f};
        skyColor = {1,1,1,air.clouds.coverage};
    }
    masks.fill(glm::uvec2(0));
    if (lighting.points.empty()) return;

    // Recover the orthonormal camera coordinates from clip x/y/w.
    // The part parallel to the viewing direction is the TAA offset.
    const auto rows = glm::transpose(camera);
    const glm::vec3 forward(rows[3]), right(rows[0]), down(rows[1]);
    const glm::vec2 shift(glm::dot(forward,right),glm::dot(forward,down));
    const glm::vec2 zoom(glm::length(right-shift.x*forward),glm::length(down-shift.y*forward));
    std::array<float,slices+1> boundaries;
    for (int z = 0; z <= slices; ++z) boundaries[z] = nearPlane*std::exp2(float(z)/scale);
    boundaries.back() = farPlane;
    std::array<float,height+1> slopes;
    for (int y = 0; y <= height; ++y) slopes[y] = (2.f*y/height - 1 - shift.y)/zoom.y;

    for (size_t i = 0; i < lighting.points.size(); ++i) {
        const auto& light = lighting.points[i];
        if (!finite(light.position) || !finite(light.intensity) || glm::any(glm::lessThan(light.intensity, glm::vec3(0))) ||
            !(light.sourceRadius >= 0.001f && light.range >= light.sourceRadius && light.range <= 1e5f))
            throw std::invalid_argument("Invalid point light");
        const auto& mesh = light.mesh;
        if (mesh.count) {
            validateEmitterRange(mesh,lighting.triangles.size());
            if (!finite(light.intensity*(4.f/mesh.area)))
                throw std::invalid_argument("Invalid emissive radiance");
            for (size_t j = 0; j < i; ++j)
                if (points[j].mesh.count && points[j].mesh.instanceSlot == mesh.instanceSlot)
                    throw std::invalid_argument("Multiple emission groups for a single instance");
        }
        auto& packed = points[i];
        packed = {light.position,light.range,light.intensity,light.sourceRadius,mesh};
        if (!mesh.count) packed.mesh.guide = {};
        if (light.moving) {
            if (mesh.count) throw std::invalid_argument("Local light motion tracking requires a spherical source");
            packed.mesh.guide.y.y = 1.f;
        }
        if (light.spot.outer != 0 || light.spot.inner != 0) {
            if (mesh.count) throw std::invalid_argument("Spot cones require spherical light sources");
            const BeamShape shape(light.spot);
            packed.mesh.guide.x = {shape.axis,shape.outer};
            packed.mesh.guide.y.x = shape.scale;
        }
        if (light.intensity == glm::vec3(0)) continue;

        const auto clip = camera*glm::vec4(light.position,1);
        const auto center = (glm::vec2(clip)-shift*clip.w)/zoom;
        // Conservative padding covers logarithmic slice and clip-space
        // rounding on either side of the CPU/shader boundary.
        const float radius = light.range + 0.0001f*(1+light.range+std::abs(clip.w));
        const auto word = int(i/32);
        const auto bit = 1u << (i%32);
        for (int z = 0; z < slices; ++z) {
            const float nearZ = boundaries[z], farZ = boundaries[z+1];
            const float dz = clip.w-std::clamp(clip.w,nearZ,farZ);
            const float depthBudget = radius*radius-dz*dz;
            if (depthBudget < 0) continue;
            const float a = std::max(nearZ,clip.w-radius);
            const float b = std::min(farZ,clip.w+radius);
            for (int y = 0; y < height; ++y) {
                // A lower bound on squared distance in Y and Z leaves a
                // conservative horizontal span, even for lights containing
                // the eye. Project the span at both clipped depth limits.
                const float lo = std::min(slopes[y]*a,slopes[y]*b);
                const float hi = std::max(slopes[y+1]*a,slopes[y+1]*b);
                const float dy = center.y-std::clamp(center.y,lo,hi);
                const float rowBudget = depthBudget-dy*dy;
                if (rowBudget < 0) continue;
                const float dx = std::sqrt(rowBudget);
                const float left = (center.x-dx)*zoom.x;
                const float rightEdge = (center.x+dx)*zoom.x;
                const float first = (std::min(left/a,left/b)+shift.x+1)*0.5f*width;
                const float last = (std::max(rightEdge/a,rightEdge/b)+shift.x+1)*0.5f*width;
                if (first > width+0.001f || last < -0.001f) continue;
                const int start = int(std::max(0.f,first-0.001f));
                const int end = int(std::min(float(width-1),last+0.001f));
                for (int x = start; x <= end; ++x) masks[(z*height+y)*width+x][word] |= bit;
            }
        }
    }
}
namespace {
// Inverse of faceDirection in the environment baker, using the base mip.
float skyLuminance(const Environment& sky, glm::vec3 direction) {
    const auto a = glm::abs(direction);
    unsigned face;
    glm::vec2 uv;
    if (a.x >= std::max(a.y, a.z)) {
        face = direction.x > 0 ? 0 : 1;
        uv = glm::vec2(face == 0 ? -direction.z : direction.z, -direction.y) / a.x;
    } else if (a.y >= a.z) {
        face = direction.y > 0 ? 2 : 3;
        uv = glm::vec2(direction.x, face == 2 ? direction.z : -direction.z) / a.y;
    } else {
        face = direction.z > 0 ? 4 : 5;
        uv = glm::vec2(face == 4 ? direction.x : -direction.x, -direction.y) / a.z;
    }
    constexpr auto side = Environment::side;
    const auto px = glm::min(glm::uvec2((uv * 0.5f + 0.5f) * float(side)), glm::uvec2(side-1));
    const auto index = ((face * side + px.y) * side + px.x) * 2;
    const auto rg = glm::unpackHalf2x16(sky.radiance[index]);
    const auto ba = glm::unpackHalf2x16(sky.radiance[index+1]);
    return glm::dot(glm::vec3(rg, ba.x), glm::vec3(0.2126f, 0.7152f, 0.0722f));
}
} // namespace

SkyDistribution::SkyDistribution(const Environment& environment) {
    if (environment.radiance.size() != Environment::cubeWords)
        throw std::invalid_argument("Invalid sky distribution input");
    constexpr unsigned size = width * height;
    std::vector<double> mass(size);
    double sum = 0;
    for (unsigned i = 0; i < size; ++i) {
        const float y = 1.f - 2.f * (float(i / width) + 0.5f) / height;
        const float phi = 2.f * glm::pi<float>() * (float(i % width) + 0.5f) / width;
        const float r = std::sqrt(1.f-y*y);
        const auto luminance = skyLuminance(environment, {r*std::cos(phi), y, r*std::sin(phi)});
        if (!std::isfinite(luminance) || luminance < 0.f) throw std::invalid_argument("Invalid sky sample");
        sum += mass[i] = luminance;
    }
    entries.resize(size);
    std::vector<unsigned> small, large;
    auto partition = [&](unsigned i) { (mass[i] < 1 ? small : large).push_back(i); };
    for (unsigned i = 0; i < size; ++i) {
        // Mix in a uniform component for directions missed by the coarse histogram.
        mass[i] = sum > 0 ? 0.05 + 0.95 * size * mass[i] / sum : 1.0;
        entries[i] = {1.f, i, float(mass[i] / (4.0 * glm::pi<double>())), 0};
        partition(i);
    }
    while (!small.empty() && !large.empty()) {
        const auto lo = small.back(), hi = large.back();
        small.pop_back();
        large.pop_back();
        entries[lo].threshold = float(mass[lo]);
        entries[lo].alternate = hi;
        mass[hi] -= 1 - mass[lo];
        partition(hi);
    }
}
} // namespace cosmic
