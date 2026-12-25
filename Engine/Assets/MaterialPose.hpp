#pragma once

#include <Assets/Material.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <cmath>

namespace cosmic {

// A controller owns the numeric part of a material. All actors continue
// sharing the source images, sampler bindings, UV streams and shader
// layout. The first four rows follow native rows 4–7, followed by the
// six MaterialOptics vectors and a final row for phase and retroreflection.
struct MaterialPose {
    static constexpr uint32_t medium=4+uint32_t(opticalFactors.size());
    static constexpr uint32_t rows=medium+1;
    std::array<glm::vec4,rows> factors{};
    glm::vec3 emission{};
    float cutoff{};
    struct Transform : TextureTransform {
        Transform()=default;
        Transform(const TextureTransform& value):TextureTransform(value) {}
        // A nonuniform scale after a rotation cannot always be reduced
        // to KHR's rotation after scale. Four coefficients cover both.
        std::optional<glm::vec4> basis;
        glm::vec4 matrix() const {
            if (basis) return *basis;
            const auto c=std::cos(rotation),s=std::sin(rotation);
            return {c*scale[0],-s*scale[1],s*scale[0],c*scale[1]};
        }
        bool valid() const {
            if (!TextureTransform::valid()) return false;
            if (basis) for (int i=0;i<4;++i) if (!std::isfinite((*basis)[i])) return false;
            return true;
        }
        bool operator==(const Transform&) const = default;
    };
    std::vector<Transform> transforms;
    bool operator==(const MaterialPose&) const = default;
};

} // namespace cosmic
