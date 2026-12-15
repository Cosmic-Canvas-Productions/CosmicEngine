#pragma once

#include <glm/glm.hpp>

namespace cosmic {

struct CloudLayer {
    float coverage{};          // 0..1 field threshold
    float base = 1400.f;       // meters above the observer
    float depth = 1700.f;      // meters
    float extinction = 0.024f; // per meter at peak density
    glm::vec2 offset{};        // world X,Z in meters
    bool moving{};             // Permit temporal reuse during continuous advection.
    bool temporal = true;      // Set false for a fresh ray march on each weather update.
    static constexpr float stepLimit = 3.f; // meters between submitted frames
    bool operator==(const CloudLayer&) const = default;
};

// Spherical Earth profile. The observer defines the altitude of the local
// world for distant lighting. Moving around a building does not rebake the
// sky. Local participating media are integrated separately in world meters.
struct Atmosphere {
    bool enabled{};
    float altitude = 2.f;      // meters above the model ground
    float aerosol = 1.f;       // extinction relative to the reference profile
    float ozone = 300.f;       // Dobson units
    float anisotropy = 0.8f;   // Cornette-Shanks asymmetry parameter
    glm::vec3 ground{0.16f,0.15f,0.14f};
    float sourceLux = 130000.f; // normal illuminance before atmospheric losses
    glm::vec3 sourceTint{1.f};
    bool multiple = true;
    CloudLayer clouds{};
    bool overrideSun{}, overrideSky{}; // use independent photometric controls
    bool operator==(const Atmosphere&) const = default;
    void validate() const;
};

struct SolarBeam {
    glm::vec3 transmittance;
    glm::vec3 tint;
    float illuminance;
};

// The sky shaders use these same coefficients in inverse kilometers.
inline constexpr glm::vec3 rayleighPerKm{0.00580234f,0.01355776f,0.03310001f};
inline constexpr glm::vec3 ozonePerKm{0.000649717f,0.0018809f,0.000085017f};
inline constexpr float miePerKm = 0.00444f;
inline constexpr float planetRadiusKm = 6360.f, atmosphereHeightKm = 100.f;
SolarBeam solarBeam(const Atmosphere& air, float elevationSine, float angularRadius);
} // namespace cosmic
