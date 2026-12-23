#pragma once

#include <glm/glm.hpp>

#include <array>
#include <optional>

namespace cosmic {

// Water over a diffuse, porous substrate. This is coverage of a second
// surface response, independent of geometry opacity and metalness.
struct WaterFilm {
    float coverage{};
    float pooling{};                   // 0 uniform, 1 broken pools
    float roughness = 0.115f;          // perceptual GGX roughness
    float normalStrength = 0.08f;
    float ior = 1.333f;
    float thickness = 0.001f;          // meters along the interface normal
    glm::vec3 absorption{0.35f, 0.065f, 0.015f}; // m^-1
    bool operator==(const WaterFilm&) const = default;
    void validate() const;
};

// GPU storage shared with Lighting.slang. Each node at mu=(i/127)^2
// stores RGB one-way throughput and the coat's directional albedo.
struct FilmTable {
    static constexpr int count = 128;
    glm::vec4 settings{}; // coverage, pooling, roughness, normal strength
    glm::vec4 mean{};     // cosine-weighted RGB throughput, 1 / eta^2
    glm::vec4 recycle{};  // internal diffuse return including TIR, eta
    std::array<glm::vec4, count> directions{};

    explicit FilmTable(const WaterFilm& film);
    FilmTable() = default;
    glm::vec4 sample(float cosine) const;
private:
    friend class FilmCache;
    float integrate(const WaterFilm& film);
};
static_assert(sizeof(FilmTable) == (3 + FilmTable::count) * 16);

// Owned by one fenced scene slot. Changing coverage, normal strength or
// the pool distribution never requires re-integrating the dielectric.
class FilmCache {
public:
    const FilmTable& update(const WaterFilm& film);
    float meanReflection() const { return response.settings.x > 0 ? reflection : 0; }
private:
    std::optional<WaterFilm> previous;
    FilmTable response;
    float reflection{};
};

} // namespace cosmic
