#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace cosmic::microfacet {

// Hammersley points on a disk, reused across the entire bake. The second
// coordinate is the radical inverse in base two.
template<unsigned Count>
const auto& disk() {
    static const auto samples = [] {
        std::array<glm::dvec2, Count> result;
        for (unsigned i = 0; i < Count; ++i) {
            double angle = 0, bit = std::numbers::pi_v<double>;
            for (unsigned j = i; j; j >>= 1, bit *= 0.5)
                if (j & 1u) angle += bit;
            const double r = std::sqrt((i + 0.5) / Count);
            result[i] = {r * std::cos(angle), r * std::sin(angle)};
        }
        return result;
    }();
    return samples;
}

// Directional integral of height-correlated Smith GGX, sampling visible
// normals (Heitz 2018). The distribution and PDF cancel to G2 / G1.
// The caller supplies the scalar or vector response at V.H.
template<unsigned Count, class Response>
auto integrate(double cosine, double alpha, Response response) {
    if (alpha <= 0) return response(cosine);
    const double nv = std::max(cosine, 1e-8);
    const glm::dvec3 v(std::sqrt(1.0 - nv*nv), 0.0, nv);
    const glm::dvec3 vh = glm::normalize(glm::dvec3(v.x*alpha, 0.0, nv));
    const glm::dvec3 t1(0,1,0), t2(-vh.z,0,vh.x);
    const double mix = 0.5 + 0.5*vh.z;
    const auto smith = [alpha](double n) { return std::sqrt(n*n + (1.0-n*n)*alpha*alpha); };
    const double sv = smith(nv);
    decltype(response(1.0)) sum(0);
    for (const auto& xy : disk<Count>()) {
        const double x = xy.x, y = (1-mix) * std::sqrt(1.0 - x*x) + mix * xy.y;
        const auto nh = t1*x + t2*y + vh * std::sqrt(std::max(0.0, 1.0 - x*x - y*y));
        const auto h = glm::normalize(glm::dvec3(nh.x*alpha, nh.y*alpha, std::max(nh.z, 0.0)));
        const double vhDot = glm::clamp(glm::dot(v,h), 0.0, 1.0);
        const double nl = 2.0 * vhDot * h.z - nv;
        if (nl > 0) sum += response(vhDot) * ((nl * (nv+sv)) / (nl*sv + nv*smith(nl)));
    }
    return sum / double(Count);
}

// Store the small missing fraction directly so half precision retains
// useful information at smooth roughnesses. The bias is Schlick's F90
// weight. Single scatter = F0 * (1 - loss) + (1 - F0) * bias.
inline glm::vec2 response(double cosine, double roughness) {
    const auto weighted = integrate<8192>(cosine,roughness*roughness,[](double vh) {
        const double x = 1-vh, x2 = x*x;
        return glm::dvec2{1,x2*x2*x};
    });
    return {float(std::max(0.0,1-weighted.x)),float(weighted.y)};
}

} // namespace cosmic::microfacet
