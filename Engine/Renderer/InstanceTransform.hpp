#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace cosmic::instance {

// A collapsed ancestor followed by a rotation can lose its exact zero
// determinant when the world matrix is rounded to floats. If the determinant
// is within the rounding error of its triple product, project the original
// vertices directly. This decision never changes the authored matrix.
inline auto determinantTolerance(const auto& linear) {
    const auto largest=[](auto v) {
        v=glm::abs(v);
        return std::max({v.x,v.y,v.z});
    };
    const auto limit=16*std::numeric_limits<float>::epsilon();
    return limit*largest(linear[0])*largest(linear[1])*largest(linear[2]);
}

inline bool needsProjection(const glm::mat3& linear,float determinant) {
    // A finite volume can conceal an unrepresentable two-axis
    // cofactor, e.g. diag(s,s,1/s). Keep both cross products and the
    // reciprocal determinant in the normal float range on the fast path.
    for (int i=0;i<3;++i) {
        const auto axis=glm::abs(linear[i]);
        const float extent=std::max({axis.x,axis.y,axis.z});
        if (extent<0x1p-63f || extent>=0x1p63f) return true;
    }
    return !std::isfinite(determinant) || std::abs(determinant)>0x1p126f ||
           std::abs(determinant)<=std::max(std::numeric_limits<float>::min(),determinantTolerance(linear));
}

// The xyz block maps normals. Its final column carries no translation,
// so w marks ordinary geometry (1), world-space ray geometry with a
// usable inverse (2), a singular surface (0), or no surviving area (-1).
inline glm::mat4 normalTransform(const glm::mat3& linear) {
    const float determinant=glm::determinant(linear);
    if (!std::isfinite(determinant)) {
        for (int i=0;i<3;++i) for (int j=0;j<3;++j)
            if (!std::isfinite(linear[i][j])) throw std::invalid_argument("Invalid instance transform");
    }
    if (!needsProjection(linear,determinant)) return glm::mat4(glm::transpose(glm::inverse(linear)));

    // The cofactor matrix transports oriented area without division by a
    // determinant. Scale it uniformly to keep normalized directions usable
    // even for very small or very large surfaces.
    const glm::dmat3 m(linear);
    const glm::dmat3 area(glm::cross(m[1],m[2]),glm::cross(m[2],m[0]),glm::cross(m[0],m[1]));
    const auto radius=glm::max(glm::abs(area[0]),glm::max(glm::abs(area[1]),glm::abs(area[2])));
    const auto maximum=std::max({radius.x,radius.y,radius.z});
    glm::mat4 normal(0);
    if (maximum>0) {
        const auto precise=glm::dot(m[0],area[0]);
        // A well-conditioned unit conversion can overflow or underflow the float
        // determinant even when its inverse fits. Build rays in world
        // space as before, but keep the representable inverse for chart lookup.
        if (std::abs(precise)>determinantTolerance(m) &&
            maximum<=std::numeric_limits<float>::max()*std::abs(precise)) {
            normal=glm::mat4(area*(1./precise));
            normal[3].w=2;
            return normal;
        }
        const auto sign=precise<0 ? -1. : 1.;
        normal=glm::mat4(area*(sign/maximum));
        normal[3].w=0;
    } else normal[3].w=-1;
    return normal;
}

} // namespace cosmic::instance
