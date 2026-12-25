#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace cosmic::sheen {

// Charlie distribution of fiber micro-normals (Conty Estevez and Kulla).
// Bake its projected area and directional response from the same NDF.
class FiberDistribution {
    static constexpr double pi = std::numbers::pi_v<double>;
    static constexpr unsigned samples = 160;
    double exponent;

    struct Ring {
        double mu, sine, projected;
    };
    std::array<Ring,samples> rings{};

    double density(double sineSquared) const {
        return (2+exponent)/(2*pi)*std::pow(std::clamp(sineSquared,0.,1.),0.5*exponent);
    }

    // Integral of D(m) * max(0, v.m). For fixed m.z integrate the
    // clipped cosine a + b cos(phi) analytically over azimuth.
    double area(double mu) const {
        const double s = std::sqrt(1-mu*mu);
        constexpr unsigned count = 1024;
        double sum = 0;
        for (unsigned i = 0; i < count; ++i) {
            const double n = (i+0.5)/count;
            const double a = mu*n, b = s*std::sqrt(1-n*n);
            const double projected = b <= a ? 2*pi*a :
                2*(a*std::acos(-a/b)+std::sqrt(b*b-a*a));
            sum += density(1-n*n)*projected;
        }
        return sum/count;
    }

public:
    explicit FiberDistribution(double roughness) : exponent(1/std::max(1.0/127.0,roughness)) {
        for (unsigned i = 0; i < samples; ++i) {
            const double mu = (i+0.5)/samples;
            rings[i] = {mu,std::sqrt(1-mu*mu),area(mu)};
        }
    }

    // Integrate over light directions. Smith's height-correlated form
    // uses G1(mu)=mu/A(mu). The expressions stay finite at grazing views.
    glm::vec2 response(double nv) const {
        static const auto azimuth = [] {
            std::array<double,samples> values;
            for (unsigned j = 0; j < samples; ++j) values[j] = std::cos(pi*(j+0.5)/samples);
            return values;
        }();
        const double av = area(nv);
        if (nv == 0) return {float(av),1.f};
        const double s = std::sqrt(1-nv*nv);
        double total = 0;
        for (const auto& ring : rings) {
            const double nl = ring.mu;
            const double denom = 4*(nl*av+nv*ring.projected-nv*nl);
            const double z2 = (nl+nv)*(nl+nv);
            double sum = 0;
            for (const double cosine : azimuth) {
                const double vh2 = 2*(1+nv*nl+s*ring.sine*cosine);
                sum += density(1-z2/vh2);
            }
            total += sum*nl/denom;
        }
        return {float(av),float(total*(2*pi/(samples*samples)))};
    }
};
} // namespace cosmic::sheen
