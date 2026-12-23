#include <Renderer/Lighting.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
constexpr double pi = std::numbers::pi;
void expect(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

// Independent quadrature over the GGX normal distribution. This exercises
// both the Jacobian of reflection and configurations the VNDF never sees.
double interfaceIntegral(double nv, double roughness, double eta) {
    constexpr int n = 384;
    const double vx = std::sqrt(1 - nv*nv), a = roughness*roughness;
    const double gv = std::hypot(nv, a*vx);
    double sum = 0;
    for (int i = 0; i < n; ++i) {
        const double u = (i+0.5) * (pi/2) / n;
        const double theta = std::atan(a * std::tan(u));
        const double nh = std::cos(theta), hx = std::sin(theta);
        for (int j = 0; j < n; ++j) {
            const double vh = vx * hx * std::cos(2*pi * (j+0.5) / n) + nv*nh;
            const double nl = 2*vh*nh - nv;
            if (nl <= 0) continue;
            const double gl = std::sqrt(nl*nl + (1-nl*nl)*a*a);
            const double g = std::sqrt(eta*eta + vh*vh - 1);
            const double rs = (g-vh)/(g+vh);
            const double rp = (vh*(g+vh)-1)/(vh*(g-vh)+1);
            const double f = 0.5 * rs*rs * (1+rp*rp);
            sum += f * 2*nl*vh * std::sin(2*u) / (nh * (nl*gv+nv*gl));
        }
    }
    return sum * (pi/2) / (n*n);
}

// Explicit diffuse round trips in the water. Integrate the interior
// hemisphere directly, including both sides of the critical angle.
double trapped(double rho, double t, double eta, const cosmic::FilmTable& table) {
    double bounce = 0;
    constexpr int n = 65536;
    for (int i = 0; i < n; ++i) {
        const double c = (i+0.5) / n;
        const double k = 1 - (1-c*c)*eta*eta;
        const double r = k > 0 ? table.sample(float(std::sqrt(k))).a : 1;
        bounce += std::exp(-2*t/c) * 2*c * r / n;
    }
    double series = 0;
    for (double power = rho; power > 1e-12; power *= rho*bounce) series += power;
    return series;
}
} // namespace

void testWaterFilm() {
    using namespace cosmic;
    WaterFilm film;
    film.coverage = 1;
    film.absorption = {};
    double error = 0, furnace = 0, loss = 0;
    for (auto roughness : {0.06f, 0.115f, 0.35f, 0.65f}) {
        film.roughness = roughness;
        const FilmTable table(film);
        for (const float nv : {0.005f, 0.04f, 0.16f, 0.5f, 0.84f, 1.f}) {
            const auto response = table.sample(nv);
            const double coat = interfaceIntegral(nv, roughness, film.ior);
            error = std::max(error, std::abs(coat-response.w));
            const double full = coat + response.x * table.mean.x * table.mean.w / (1-table.recycle.x);
            furnace = std::max(furnace, std::abs(full-1));
        }
    }
    film.roughness = 0.19f;
    film.absorption = {7.f, 52.f, 350.f};
    film.thickness = 0.004f;
    const FilmTable tinted(film);
    for (int i = 0; i < 3; ++i) {
        const double tau = double(film.absorption[i]) * film.thickness;
        for (const double rho : {0.04, 0.56, 1.0}) {
            const auto accumulated = trapped(rho, tau, film.ior, tinted);
            const double model = rho / (1 - rho*tinted.recycle[i]);
            loss = std::max(loss, std::abs(model-accumulated));
            for (float nv : {0.01f, 0.33f, 1.f}) {
                const auto f = tinted.sample(nv);
                const double power = f.w + model * f[i] * tinted.mean[i] * tinted.mean.w;
                expect(power >= f.w && power < 1, "Absorbing water stack emitted energy");
            }
        }
    }
    std::cout << "Coat quadrature error " << error << ", furnace " << furnace
              << ", absorbing bounce series " << loss << '\n';
    expect(error < 0.002 && furnace < 0.002 && loss < 0.00015, "Layered water energy regression");
    expect(tinted.mean.x > tinted.mean.y && tinted.mean.y > tinted.mean.z, "Absorption channel order");
    // The local-light estimate integrates the interface over projected
    // solid angle. Absorption changes transmission, never reflection.
    FilmCache coat;
    (void)coat.update(film);
    const float reflected = coat.meanReflection();
    const auto tau = film.absorption;
    film.absorption = {};
    const auto& clear = coat.update(film);
    expect(reflected > 0 && std::abs(reflected+clear.mean.x-1) < 2e-6f &&
           std::abs(reflected-coat.meanReflection()) < 2e-6f, "Incorrect projected water reflectance");
    film.absorption = tau;
    film.coverage = 0;
    (void)coat.update(film);
    expect(coat.meanReflection() == 0, "Dry surface retained water reflection");
    film.coverage = 1;
    (void)coat.update(film);
    expect(coat.meanReflection() == reflected, "Water reflection lost after reactivation");
    FilmCache cache;
    auto first = cache.update(film);
    film.coverage = 0;
    expect(cache.update(film).settings.x == 0, "Dry state retained a film");
    film.coverage = 0.5f;
    expect(cache.update(film).directions == first.directions, "Coverage altered physical layer");
    film.ior = 1.8f;
    expect(cache.update(film).directions != first.directions, "Stale optical response");
    Lighting lighting;
    LightState saved;
    saved.assign(lighting);
    lighting.film = film;
    expect(!saved.matches(lighting), "Water edit retained transport history");
    try {
        film.ior = 0.75f;
        film.validate();
        throw std::runtime_error("Invalid IOR accepted");
    } catch (const std::invalid_argument&) {}
}
