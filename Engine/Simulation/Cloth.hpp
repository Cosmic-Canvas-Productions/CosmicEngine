#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace cosmic::simulation {

// SI units. A regular grid can distinguish warp and weft.
struct ClothMaterial {
    float massPerArea = 0.32f;       // kg / m^2
    glm::vec2 stretch{2500,3200};    // N / m, weft and warp
    float shear = 340;              // N / m, diagonal yarns
    glm::vec2 bending{0.003f,0.006f}; // N m, rest-curvature stiffness
    float damping = 0.62f;          // 1 / s
    float pressure = 1.05f;         // normal drag coefficient
    float skinFriction = 0.035f;
};

struct ClothPlane {
    glm::vec3 normal;
    float offset; // dot(x,normal) >= offset
    float friction = 0.38f;
};

struct ClothSphere {
    glm::vec3 center;
    float radius;
    float friction=.38f;
};

// Arbitrary triangle connectivity. Stretch stiffness is isotropic (N/m).
// Bending stiffness in N m resists signed dihedral angle changes.
struct SurfaceMaterial {
    float massPerArea=.32f, stretch=3200.f, bending=.006f;
    float damping=.62f, pressure=1.05f, skinFriction=.035f;
};

class ClothPatch {
public:
    static constexpr uint32_t frequency = 240;
    static constexpr float step = 1.f / frequency;

    ClothPatch(uint32_t columns, uint32_t rows, std::span<const glm::vec3> rest,
               bool pinLastRow, ClothMaterial material = {});
    // pinned has one zero or one per vertex. Winding may differ between
    // adjacent faces. Nonmanifold edges must be split by the author.
    ClothPatch(std::span<const glm::vec3> rest, std::span<const uint32_t> triangles,
               std::span<const uint8_t> pinned, SurfaceMaterial material = {});
    void reset();
    // One small XPBD step. Supply either one uniform air velocity or
    // a field sampled at the grid nodes. No allocations during stepping.
    void advance(std::span<const glm::vec3> air, glm::vec3 gravity,
                 std::span<const ClothPlane> contacts = {},
                 std::span<const ClothSphere> spheres = {},
                 std::span<const glm::vec3> targets = {});
    std::span<const glm::vec3> positions() const { return x; }
    std::span<const glm::vec3> previous() const { return prior; }
    std::span<const glm::vec3> velocities() const { return v; }
    std::span<const glm::vec3> bind() const { return rest; }
    float totalMass() const { return mass; }

private:
    struct Edge {
        uint32_t a,b;
        float length, wa, wb;
    };
    struct Curve {
        uint32_t center, stride;
        glm::vec3 target;
        glm::vec3 weights;
    };
    struct Tether {
        uint32_t particle, anchor;
        float limit;
    };

    void predict(std::span<const glm::vec3> air, glm::vec3 gravity);
    struct Hinge {
        uint32_t a,b,c,d;
        float angle, compliance;
    };
    void project();
    void projectHinge(const Hinge& hinge);
    std::vector<uint32_t> triangles;
    std::vector<Hinge> hinges;
    uint32_t width{}, height{};
    float mass{}, decay{}, pressure{}, friction{};
    bool reverse{};
    std::vector<glm::vec3> rest, x, prior, v, force;
    std::vector<float> inverseMass;
    std::vector<Edge> stretch, shear;
    std::vector<Curve> curves;
    std::vector<Tether> tethers;
};

} // namespace cosmic::simulation
