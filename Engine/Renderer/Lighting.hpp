#pragma once

#include <Renderer/Renderer.hpp>
#include <Renderer/EmitterProjection.hpp>
#include <Assets/Environment.hpp>

namespace cosmic {

// Linear Rec.709 color on the Planckian locus with unit photopic luminance.
glm::vec3 blackbody(float kelvin);

// The color is normalized to unit photopic luminance. Flux is integrated
// over all outgoing directions before applying the gameplay range cutoff.
PointLight spotLight(glm::vec3 position, SpotCone cone, float lumens, glm::vec3 color,
                     float range, float sourceRadius);
float spotResponse(SpotCone cone, glm::vec3 outgoing);
glm::vec3 sunDirection(float azimuth, float elevation); // radians
glm::mat4 sunProjection(RenderScene& scene, glm::vec3 direction);

// Owning snapshot of incident illumination. Lens, exposure and display
// settings do not change irradiance arriving at a world-space surface.
struct LightState {
    glm::vec3 powers{};
    Daylight daylight{};
    WaterFilm film{};
    uint64_t emitterScene{};
    std::vector<PointLight> local;
    std::vector<LightTriangle> triangles;

    // The reference requires strict equality. Interactive transport can
    // reuse static lighting across small cloud, sun and local light steps.
    bool matches(const Lighting& illumination) const;
    bool tracks(const Lighting& illumination, uint64_t* moved = nullptr) const;
    float solarTravel(const Daylight& next) const; // Per-frame displacement in apparent solar radii.
    void assign(const Lighting& illumination);
private:
    bool matchesEnvironment(const Lighting& illumination) const;
};

// Storage layout shared with the lighting shader. One bit per point source,
// grouped in screen tiles with logarithmic depth slices.
struct LightGrid {
    static constexpr int width = 32, height = 18, slices = 16, capacity = 64;
    glm::vec4 photometry; // sun lux, sky lux, camera multiplier, emission multiplier
    glm::vec4 clusters; // columns, rows, log depth scale, near plane
    glm::vec4 solar; // direction, sine of angular radius
    glm::vec4 solarColor; // tint, one minus cosine of angular radius
    glm::vec4 skyColor;
    glm::vec4 skyFrame; // rotation, point count, environment mode (0 HDR, 1 sky, 2 moving clouds)
    glm::mat4 shadow{1.f};
    std::array<glm::vec4, 9> diffuse;
    struct Source {
        glm::vec3 position;
        float range;
        glm::vec3 intensity;
        float sourceRadius;
        EmitterRange mesh; // Non-mesh lights reuse guide.x and guide.y for the cone profile.
    };
    static_assert(sizeof(Source) == 144 && offsetof(Source,intensity) == 16 && offsetof(Source,mesh) == 32);
    std::array<Source,capacity> points;
    std::array<glm::uvec2, width * height * slices> masks;
    Fog fog;
    FilmTable film;
    glm::uvec4 moving{}; // xy = changed local sources, z = bound geometry, w = projected film reflectance (float)
    std::array<EmitterProjection,capacity> projections;

    void movement(const LightState& previous, uint64_t changed);

    void build(const Lighting& lighting, const glm::mat4& camera, const Environment::Header& sky,
               FilmCache* films = nullptr);
};

static_assert(offsetof(LightGrid, solar) == 32 && offsetof(LightGrid, shadow) == 96 &&
              offsetof(LightGrid, points) == 304 && offsetof(LightGrid, masks) == 9520 &&
              offsetof(LightGrid, fog) == 9520 + 8 * LightGrid::width * LightGrid::height * LightGrid::slices &&
              offsetof(LightGrid, film) == offsetof(LightGrid, fog) + sizeof(Fog) &&
              offsetof(LightGrid, moving) == offsetof(LightGrid, film) + sizeof(FilmTable) &&
              offsetof(LightGrid, projections) == offsetof(LightGrid, moving) + sizeof(glm::uvec4) &&
              sizeof(LightGrid) == offsetof(LightGrid, projections) + LightGrid::capacity*sizeof(EmitterProjection));

// Equal solid-angle latitude / longitude cells for explicit sky sampling.
// Each entry contains an alias threshold, alternate cell and probability
// density per steradian for samples that land in the original cell.
struct SkyDistribution {
    struct Entry {
        float threshold;
        uint32_t alternate;
        float density;
        uint32_t reserved;
    };
    static constexpr uint32_t width = 256, height = 128;
    std::vector<Entry> entries;
    explicit SkyDistribution(const Environment& environment);
};
static_assert(sizeof(SkyDistribution::Entry) == 16);

} // namespace cosmic
