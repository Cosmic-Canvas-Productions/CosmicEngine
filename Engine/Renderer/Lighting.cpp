#include "Lighting.hpp"
#include "Emitters.hpp"
#include <Assets/CubeAddress.hpp>
#include "RenderScene.hpp"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace cosmic {
namespace {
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
float capHeight(double angle) {
    const auto s=std::sin(.5*angle);
    return float(2*s*s);
}

struct BeamShape {
    glm::vec3 axis;
    float outer, opposite, cosine, scale, solidAngle;

    explicit BeamShape(SpotCone cone) {
        if (!(cone.inner >= 0 && cone.outer > 0 && cone.inner <= cone.outer && cone.outer <= glm::pi<float>()))
            throw std::invalid_argument("Expected spotlight half angles 0 <= inner <= outer <= pi with outer > 0");
        axis = lightAxis(cone.direction);
        const float inner = capHeight(cone.inner);
        outer = capHeight(cone.outer);
        // Keep the opposite cap for narrow transitions near 180 degrees.
        const auto c=std::cos(.5*double(cone.outer));
        opposite=cone.outer==glm::pi<float>() ? 0.f : float(2*c*c);
        // Cosine is the well-conditioned coordinate at the equator. A
        // narrow transition there can disappear in both cap heights.
        cosine=cone.outer==glm::half_pi<double>() ? 0.f : float(std::cos(cone.outer));
        const auto width=float(2*std::sin(.5*(double(cone.outer)+cone.inner))*
                                   std::sin(.5*(double(cone.outer)-cone.inner)));
        // A zero scale represents a hard boundary, including the 180-degree cap.
        scale = cone.inner==cone.outer ? 0.f : 1.f/width;
        if (!(outer > 0 && scale >= 0 && std::isfinite(scale)))
            throw std::invalid_argument("Spotlight falloff is below floating point precision");
        // Integral of the unit plateau followed by a quadratic in cos(theta).
        solidAngle = glm::two_pi<float>()*(inner+width/3);
    }
};
} // namespace

float PointLight::extent() const {
    if (emission.shape==LightShape::Punctual || sourceRadius==0) return sourceRadius;
    const glm::dmat3 a(frame);
    double bound{};
    if (emission.shape==LightShape::Rectangle) {
        bound=std::max(glm::length(a[0]+a[1]),glm::length(a[0]-a[1]));
    } else {
        // Row sums of A' A bound the square of the maximum stretch.
        // Tight on orthogonal axes and conservative under shear.
        const auto gram=glm::transpose(a)*a;
        for (int i=0;i<3;++i) {
            const auto v=glm::abs(gram[i]);
            bound=std::max(bound,v.x+v.y+v.z);
        }
        bound=std::sqrt(bound);
    }
    const double r=sourceRadius*bound;
    const float rounded=float(r);
    return rounded<r ? std::nextafter(rounded,std::numeric_limits<float>::infinity()) : rounded;
}

namespace {
// Non-mesh sources have no triangle partitions. Their four count words
// describe shape, distance exponent, shadowing and the shutter aperture.
// Area axes, spot frames and incremental motion history are mutually exclusive.
void packEmission(LightGrid::Source& target,const PointLight& source) {
    auto& guide=target.mesh.guide;
    const auto& profile=source.emission;
    guide.end={0,uint32_t(profile.decay),uint32_t(!profile.shadows),0};
    const auto& controls=profile.controls;
    const auto& tint=controls.shadowColor;
    const bool spot=source.spot.outer>0;
    target.shadowFog={tint[0],tint[1],tint[2],spot ? (controls.volumetric ? controls.fogIntensity : 0.f) : 1.f};
    if (spot) {
        guide.end.w=uint32_t(controls.barnDoors) | (uint32_t(!controls.groundProjection)<<1) |
                    (uint32_t(!controls.frontFacingVolumetric)<<2);
        if (source.projectionMaterial!=UINT32_MAX) {
            target.projectionMaterial=source.projectionMaterial;
            // Rectilinear projection fits the cone to the inscribed circle.
            // A 180° or wider field has no finite perspective image plane.
            // An equidistant lens maps its full field without cropping.
            const auto theta=source.spot.outer;
            target.projectionScale=float(theta<glm::half_pi<double>() ? .5/std::tan(theta) : -.5/theta);
        }
    }
    if (spot && (controls.barnDoors || source.projectionMaterial!=UINT32_MAX)) {
        // Keep the emitted cone circular under node scale. Recover local roll
        // and handedness from the light frame without baking in its stretch.
        if (!finite(source.frame[0]) || !finite(source.frame[1]))
            throw std::invalid_argument("Invalid light projection frame");
        const auto axis=glm::normalize(glm::dvec3(source.spot.direction));
        const glm::dvec3 horizontal(source.frame[0]),vertical(source.frame[1]);
        auto right=glm::cross(axis,glm::cross(horizontal,axis));
        if (right==glm::dvec3(0)) right=glm::cross(axis,vertical);
        right=glm::normalize(right);
        if (!finite(glm::vec3(right))) throw std::invalid_argument("Degenerate light projection frame");
        const auto flip=glm::dot(glm::cross(right,axis),vertical)<0;
        guide.z={glm::vec3(right),flip ? -1.f : 1.f};
        if (controls.barnDoors) for (int i=0;i<4;++i) {
            const auto theta=controls.doorAngles[size_t(i)];
            guide.areas[i]=std::sin(theta);
            guide.offset[i]=std::abs(theta)==glm::half_pi<float>() ? 0.f : std::cos(theta);
        }
    }
    const auto& d=profile.falloff;
    target.attenuation={d.nearStart,d.nearEnd,d.farStart,d.farEnd};
    target.decayStart=d.decayStart;
    if (source.directional && (d.nearEnabled || d.farEnabled || d.decayStart>0)) {
        if (!finite(source.position)) throw std::invalid_argument("Invalid directional light origin");
        guide.z={source.position,0};
    }
    target.attenuationFlags=uint32_t(d.nearEnabled) | (uint32_t(d.farEnabled)<<1);
    if (!profile.enabled || (profile.cone && source.spot.outer==0)) target.intensity={};
    if (profile.shape==LightShape::Punctual || !source.sourceRadius) return;
    if (!finite(source.frame[0]) || !finite(source.frame[1]) || !finite(source.frame[2]))
        throw std::invalid_argument("Invalid light transform");
    const auto r=source.extent();
    if (!std::isfinite(r)) throw std::invalid_argument("Invalid light extent");
    target.sourceRadius=r;
    if (!(r>0)) { target.intensity={}; return; }
    const glm::dmat3 a=glm::dmat3(source.frame)*(double(source.sourceRadius)/r);
    const auto xy=glm::cross(a[0],a[1]);
    const double area=glm::length(xy), det=glm::dot(xy,a[2]);
    // A collapsed light emits no flux. Retain the component so animation
    // can restore its size. A plane does not need thickness.
    if (!(area>0) || (profile.shape!=LightShape::Rectangle && det==0)) { target.intensity={}; return; }
    guide.end.x=uint32_t(profile.shape);
    guide.x={glm::vec3(a[0]),0};
    guide.z={glm::vec3(a[1]),0};
    guide.offset={glm::vec3(a[2]),0};
    if (profile.shape==LightShape::Rectangle) {
        guide.areas={glm::vec3(xy*((det<0 ? 1. : -1.)/area)),float(area*4)};
    } else {
        // For a unit sphere mapped by A, J(direction)=abs(det A)/|A d|^3.
        // Set radiance by the projected area on the transformed XY normal.
        guide.areas={float(1/det),float(std::abs(det)/area),0,0};
        if (!finite(glm::vec3(guide.areas))) throw std::invalid_argument("Unrepresentable light aspect ratio");
    }
}
} // namespace

float spotResponse(SpotCone cone, glm::vec3 outgoing) {
    const BeamShape beam(cone);
    const auto direction=lightAxis(outgoing);
    const auto chord=direction+(beam.outer>1 ? beam.axis : -beam.axis);
    const auto cap=.5f*glm::dot(chord,chord);
    const float delta=std::abs(beam.cosine)<.5f ? glm::dot(direction,beam.axis)-beam.cosine :
                      beam.outer>1 ? cap-beam.opposite : beam.outer-cap;
    if (beam.scale==0) return delta>=0 ? 1.f : 0.f;
    const auto x = std::clamp(delta*beam.scale,0.f,1.f);
    return x*x;
}

PointLight spotLight(glm::vec3 position, SpotCone cone, float lumens, glm::vec3 color,
                     float range, float sourceRadius) {
    const BeamShape beam(cone);
    if (!finite(position) || !LightingRange::validSource(range,sourceRadius) ||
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

glm::vec4 lightFocus(glm::vec3 eye,float radius,uint32_t cells) {
    if (radius==0) return {};
    if (!(LightingRange::valid(radius) && cells && finite(eye)))
        throw std::invalid_argument("Invalid lighting coverage");
    const double pitch=2.0*radius/cells;
    return {glm::vec3(glm::round(glm::dvec3(eye)/pitch)*pitch),radius};
}

glm::vec4 cloudFocus(glm::vec3 eye,const Daylight& sun) {
    return sun.cloudShadowDistance>0 ? lightFocus(eye,sun.cloudShadowDistance,256) :
                                      glm::vec4(0,0,0,256);
}

glm::mat4 sunProjection(RenderScene& scene, glm::vec3 direction,glm::vec4 focus) {
    // The full-scene fit is independent of the camera. A local projection
    // fixes transverse resolution while retaining off-camera casters whose
    // shadows cross the selected region.
    const glm::vec3 z = -lightAxis(direction);
    const auto axis = std::abs(z.x) < 0.99f ? glm::vec3(1,0,0) : glm::vec3(0,0,1);
    const glm::vec3 x = glm::normalize(glm::cross(z, axis)), y = glm::cross(x, z);
    const glm::mat3 basis = glm::transpose(glm::mat3(x, y, z));
    const auto anchor=basis*glm::vec3(focus);
    glm::vec3 lo(1e30f), hi(-1e30f);
    if (focus.w>0) {
        lo=anchor-focus.w;
        hi=anchor+focus.w;
    }
    for (const auto& draw : scene.draws()) {
        if (draw.hidden || !draw.castShadow) continue;
        const auto& transform = scene.records()[draw.instanceSlot].world;
        const auto box = scene.primitive(draw.primitiveIndex).bounds;
        const auto center = basis * glm::vec3(transform * glm::vec4(0.5f * (box.lower + box.upper), 1));
        const auto r = (box.upper - box.lower) * 0.5f;
        const auto m = basis * glm::mat3(transform);
        const auto extent = glm::abs(m[0])*r.x + glm::abs(m[1])*r.y + glm::abs(m[2])*r.z;
        if (focus.w>0) {
            if (std::abs(center.x-anchor.x)>extent.x+focus.w || std::abs(center.y-anchor.y)>extent.y+focus.w)
                continue;
            lo.z=std::min(lo.z,center.z-extent.z);
            hi.z=std::max(hi.z,center.z+extent.z);
        } else {
            lo = glm::min(lo, center - extent);
            hi = glm::max(hi, center + extent);
        }
    }
    if (lo.x > hi.x) return glm::mat4(1);
    const auto span=focus.w>0 ? glm::vec3(2*focus.w,2*focus.w,hi.z-lo.z+.25f) : hi-lo+.25f;
    const auto scale = glm::vec3(2, 2, 1) / span;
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
        std::ranges::equal(illumination.triangles, triangles) && std::ranges::equal(illumination.emitterPaint,paint);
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
    if (aligned.points.size() != local.size()) return false;
    // The incremental movement map covers a page. An edit outside that
    // map refreshes all receivers. Unchanged large rigs still reuse history.
    if (local.size()>LightGrid::capacity) return matches(aligned);
    uint64_t changed = 0;
    for (size_t i = 0; i < local.size(); ++i) {
        const auto& a = local[i];
        const auto& b = aligned.points[i];
        if (a == b) continue;
        // Only explicitly mobile analytical sources with unchanged identity,
        // support and power. Large translations and turns are edits.
        if (a.directional || b.directional || a.range==0 || b.range==0 || !a.moving || !b.moving || a.mesh.count || b.mesh.count || a.mesh != b.mesh ||
            a.emission!=b.emission || a.emission.shape!=LightShape::Punctual ||
            a.projectionMaterial!=b.projectionMaterial ||
            ((a.emission.controls.barnDoors || a.projectionMaterial!=UINT32_MAX) && a.spot.outer>0) ||
            a.sourceRadius != b.sourceRadius || a.range != b.range || a.intensity != b.intensity ||
            a.spot.outer != b.spot.outer || a.spot.inner != b.spot.inner ||
            !(glm::distance(a.position,b.position) <= std::min(.75f,.125f*a.range)))
            return false;
        if (a.spot.outer > 0) {
            const auto travel = glm::distance(lightAxis(a.spot.direction),lightAxis(b.spot.direction));
            if (travel > std::min(.16,.4*a.spot.outer)) return false;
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
    paint.assign(illumination.emitterPaint.begin(),illumination.emitterPaint.end());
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

// Mask width is local to a page. A light's index remains global for
// emission at a hit, shadow sampling and motion history.
void buildLightPages(std::vector<LightGrid>& grids, uint64_t storageBytes,
                     const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
                     FilmCache* films, const CameraPose* pose) {
    const auto sources=lighting.points;
    const auto pages=LightBudget::pages(sources.size());
    if (pages>storageBytes/sizeof(LightGrid) || sources.size()>LightBudget::capacity)
        throw std::length_error("Lighting grid exceeds the device storage buffer range");
    // A material can be bound once. A whole-instance emitter excludes
    // every material emitter on that instance, even across a page boundary.
    if (pages>1) {
        std::unordered_set<uint64_t> meshes;
        std::unordered_set<uint32_t> owners;
        for (const auto& source:sources) {
            if (!source.mesh.count) continue;
            const auto owner=source.mesh.instanceSlot;
            const auto key=uint64_t(owner)<<32;
            const auto all=key|UINT32_MAX;
            const bool any=!owners.insert(owner).second;
            if ((any && (source.emitterMaterial==UINT32_MAX || meshes.contains(all))) ||
                !meshes.insert(key|source.emitterMaterial).second)
                throw std::invalid_argument("Overlapping mesh light material bindings");
        }
    }
    grids.resize(pages);
    for (size_t i=0;i<pages;++i) {
        auto page=lighting;
        page.points=sources.subspan(i*LightGrid::capacity);
        page.points=page.points.first(std::min<size_t>(page.points.size(),LightGrid::capacity));
        grids[i].build(page,camera,sky,films,pose);
    }
    grids.front().skyFrame.z=float(sources.size());
}

void LightGrid::build(const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
                      FilmCache* films, const CameraPose* pose) {
    std::optional<FilmCache> temporary;
    if (!films) films = &temporary.emplace();
    film = films->update(lighting.film);
    moving = {0,0,uint32_t(lighting.emitterScene != 0),std::bit_cast<uint32_t>(films->meanReflection())};
    if (lighting.points.size() > capacity) throw std::length_error("Too many sources in a single light grid page");
    if (!(lighting.sunLux >= 0 && lighting.sunLux <= 1e6f && lighting.skyLux >= 0 && lighting.skyLux <= 1e6f &&
          lighting.emissionScale >= 0 && lighting.emissionScale <= 1000 &&
          lighting.ev100 >= -10 && lighting.ev100 <= 30 && std::abs(lighting.compensation) <= 16))
        throw std::invalid_argument("Invalid camera exposure or illuminance");

    const auto projection = pose ? pose->projection : CameraProjection{};
    const auto nearPlane = projection.nearClip, farPlane = projection.farClip;
    const bool parallel = projection.orthographicHeight > 0;
    const auto& ranges=lighting.daylight;
    for (auto distance:{ranges.shadowDistance,ranges.indirectDistance,ranges.cloudShadowDistance})
        if (!(distance==0 || LightingRange::valid(distance)))
            throw std::invalid_argument("Invalid local lighting radius");
    if (!LightingRange::valid(ranges.rayDistance))
        throw std::invalid_argument("Invalid ray reach");
    cameraClip = {nearPlane,farPlane,projection.orthographicHeight,ranges.rayDistance};
    cloudRegion=cloudFocus(pose ? pose->eye : glm::vec3(0),ranges);
    const auto rows = glm::transpose(camera);
    cameraAxis = rows[3];
    if (parallel) {
        const auto axis=glm::normalize(pose->target-pose->eye);
        cameraAxis={axis,-glm::dot(axis,pose->eye)};
    }
    const float scale = parallel ? slices/(farPlane-nearPlane) : slices/std::log2(farPlane/nearPlane);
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
    const auto q=sky.rotation;
    const auto n=glm::conjugate(glm::quat(q.w,q.x,q.y,q.z))*glm::vec3(0,1,0);
    const auto& c=sky.diffuse;
    const auto zenith=glm::max(glm::vec3(0),glm::vec3(c[0]+c[1]*n.x+c[2]*n.y+c[3]*n.z+
        c[4]*(n.x*n.y)+c[5]*(n.y*n.z)+c[6]*(n.x*n.z)+c[7]*(n.x*n.x-n.y*n.y)+c[8]*(3*n.z*n.z-1)));
    const float original = glm::dot(zenith, observer), graded = glm::dot(zenith*tint, observer);
    skyColor = {tint * (graded > 1e-9f ? original / graded : 1.f), 0};
    skyFrame = {std::cos(sun.skyRotation), std::sin(sun.skyRotation), float(lighting.points.size()), 0};
    diffuse = sky.diffuse;
    // Keep the grid binary layout. The padding lane of the nine RGB
    // coefficients supplies the cube orientation and roughness range.
    const bool authored=sky.authored() && !sun.atmosphere.enabled;
    const auto orientation=authored ? q : glm::vec4(0,0,0,1);
    for (int i=0;i<4;++i) diffuse[i].w=orientation[i];
    diffuse[4].w=float((authored ? sky.mipCount : Environment::levels)-1);
    if (authored) photometry.y*=sky.intensity;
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
    const glm::vec3 forward(rows[3]), right(rows[0]), down(rows[1]);
    const glm::vec2 shift(glm::dot(forward,right),glm::dot(forward,down));
    const glm::vec2 zoom(glm::length(right-shift.x*forward),glm::length(down-shift.y*forward));
    std::array<float,slices+1> boundaries;
    for (int z = 0; z <= slices; ++z)
        boundaries[z] = parallel ? nearPlane+float(z)/scale : nearPlane*std::exp2(float(z)/scale);
    boundaries.back() = farPlane;
    std::array<float,height+1> slopes;
    for (int y = 0; y <= height; ++y) slopes[y] = (2.f*y/height - 1 - shift.y)/zoom.y;

    for (size_t i = 0; i < lighting.points.size(); ++i) {
        const auto& light = lighting.points[i];
        if (!light.emission.valid() || (light.mesh.count && (light.emission!=LightEmission{} || light.projectionMaterial!=UINT32_MAX)) ||
            (light.emission.shape!=LightShape::Punctual && (light.directional || light.spot.outer || light.spot.inner)))
            throw std::invalid_argument("Invalid light emission profile");
        if (light.directional) {
            if (light.mesh.count || light.emitterMaterial!=UINT32_MAX || light.textureScale!=0 ||
                light.spot.outer!=0 || light.spot.inner!=0 || light.emission.cone || !finite(light.intensity) ||
                glm::any(glm::lessThan(light.intensity,glm::vec3(0))))
                throw std::invalid_argument("Invalid directional light");
            points[i]={-lightAxis(light.spot.direction),ranges.rayDistance,light.intensity,0,{}};
            points[i].directional=1;
            packEmission(points[i],light);
            if (points[i].intensity!=glm::vec3(0))
                for (auto& mask:masks) mask[int(i/32)]|=1u<<(i%32);
            continue;
        }
        if (!finite(light.position) || !finite(light.intensity) || glm::any(glm::lessThan(light.intensity, glm::vec3(0))) ||
            !LightingRange::validSource(light.range,light.sourceRadius) ||
            (light.mesh.count && !LightingRange::legacySource(light.range,light.sourceRadius)))
            throw std::invalid_argument("Invalid point light");
        const auto& mesh = light.mesh;
        if (!(light.textureScale>=0 && light.textureScale<=1e9f) ||
            (!mesh.count && light.emitterMaterial!=UINT32_MAX) ||
            (light.textureScale>0 && light.emitterMaterial==UINT32_MAX))
            throw std::invalid_argument("Invalid mesh light material binding");
        if (mesh.count) {
            validateEmitterRange(mesh,lighting.triangles.size());
            if (!finite(light.intensity*(4.f/mesh.area)))
                throw std::invalid_argument("Invalid emissive radiance");
            for (size_t j = 0; j < i; ++j)
                if (points[j].mesh.count && points[j].mesh.instanceSlot == mesh.instanceSlot &&
                    (points[j].emitterMaterial==UINT32_MAX || light.emitterMaterial==UINT32_MAX ||
                     points[j].emitterMaterial==light.emitterMaterial))
                    throw std::invalid_argument("Overlapping mesh light material bindings");
        }
        auto& packed = points[i];
        packed = {light.position,light.range,light.intensity,light.sourceRadius,mesh,
                  light.emitterMaterial,light.textureScale};
        if (!mesh.count) {
            packed.mesh.guide = {};
            packEmission(packed,light);
        }
        if (light.moving) {
            if (mesh.count) throw std::invalid_argument("Local light motion tracking requires a spherical source");
            if (light.emission.shape==LightShape::Punctual) packed.mesh.guide.y.y = 1.f;
        }
        if (light.spot.outer != 0 || light.spot.inner != 0) {
            if (mesh.count) throw std::invalid_argument("Spot cones require spherical light sources");
            const BeamShape shape(light.spot);
            packed.mesh.guide.x = {shape.axis,shape.outer};
            packed.mesh.guide.y.x = shape.scale;
            packed.mesh.guide.y.z = shape.opposite;
            packed.mesh.guide.y.w = shape.cosine;
        }
        if (packed.intensity == glm::vec3(0)) continue;
        // Very large finite ranges may overflow squared-distance bounds.
        // Leave the exact cutoff to the shader for these sources.
        if (light.range==0 || light.range>1e18f) {
            for (auto& mask:masks) mask[int(i/32)]|=1u<<(i%32);
            continue;
        }

        const auto clip = camera*glm::vec4(light.position,1);
        const auto center = (glm::vec2(clip)-shift*clip.w)/zoom;
        const float depth = parallel ? glm::dot(cameraAxis,glm::vec4(light.position,1)) : clip.w;
        // Conservative padding covers logarithmic slice and clip-space
        // rounding on either side of the CPU/shader boundary.
        const float radius = light.range + 0.0001f*(1+light.range+std::abs(depth));
        const auto word = int(i/32);
        const auto bit = 1u << (i%32);
        for (int z = 0; z < slices; ++z) {
            const float nearZ = boundaries[z], farZ = boundaries[z+1];
            const float dz = depth-std::clamp(depth,nearZ,farZ);
            const float depthBudget = radius*radius-dz*dz;
            if (depthBudget < 0) continue;
            // Parallel projection has no depth-dependent magnification.
            const float a = parallel ? 1.f : std::max(nearZ,depth-radius);
            const float b = parallel ? 1.f : std::min(farZ,depth+radius);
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
    const auto side = sky.header.faceSize;
    const auto px=cubeAddress(direction,side);
    const auto index = ((px.z * side + px.y) * side + px.x)*sky.header.wordsPerPixel();
    if (sky.header.authored()) {
        const auto channel=[&](size_t i) { return std::bit_cast<float>(sky.radiance[index+i]); };
        return glm::dot(glm::vec3(channel(0),channel(1),channel(2)),observer);
    }
    const auto rg = glm::unpackHalf2x16(sky.radiance[index]);
    const auto ba = glm::unpackHalf2x16(sky.radiance[index+1]);
    return glm::dot(glm::vec3(rg, ba.x), glm::vec3(0.2126f, 0.7152f, 0.0722f));
}
} // namespace

SkyDistribution::SkyDistribution(const Environment& environment) {
    if (environment.radiance.size() != environment.header.radianceWords())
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
