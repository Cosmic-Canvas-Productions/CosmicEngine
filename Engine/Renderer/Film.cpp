#include "Film.hpp"
#include "Microfacet.hpp"

#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic {
namespace {

double fresnel(double cosine, double eta) {
    const double t = std::sqrt(1.0 - (1.0 - cosine*cosine) / (eta*eta));
    const double s = (cosine - eta*t) / (cosine + eta*t);
    const double p = (t - eta*cosine) / (t + eta*cosine);
    return 0.5 * (s*s + p*p);
}

// The complement of the interface response is the energy available
// for entry and escape through the porous layer.
double directionalAlbedo(double cosine, double alpha, double eta) {
    return microfacet::integrate<2048>(cosine,alpha,[eta](double vh) { return fresnel(vh,eta); });
}

glm::vec4 parameters(const WaterFilm& film) {
    return {film.coverage, film.pooling, film.roughness, film.normalStrength};
}

} // namespace

void WaterFilm::validate() const {
    if (!(coverage >= 0 && coverage <= 1 && pooling >= 0 && pooling <= 1 &&
          normalStrength >= 0 && normalStrength <= 1 && roughness >= 0.05f && roughness <= 1 &&
          ior >= 1.01f && ior <= 2.5f && thickness >= 0 && thickness <= 0.1f &&
          glm::all(glm::greaterThanEqual(absorption, glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(absorption, glm::vec3(1e6f)))))
        throw std::invalid_argument("Film requires coverage, pooling and normal strength in [0,1], roughness "
                                    "0.05..1, IOR 1.01..2.5, thickness 0..100 mm and absorption 0..1e6/m");
}

FilmTable::FilmTable(const WaterFilm& film) { integrate(film); }

float FilmTable::integrate(const WaterFilm& film) {
    film.validate();
    settings = parameters(film);
    if (!film.coverage) return 0;
    const double eta = film.ior, inv = 1.0 / (eta*eta);
    const double alpha = double(film.roughness) * film.roughness;
    const auto tau = glm::dvec3(film.absorption) * double(film.thickness);
    for (int i = 0; i < count; ++i) {
        const double u = double(i) / (count-1), mu = u*u;
        const double reflectance = directionalAlbedo(mu, alpha, eta);
        const double inside = std::sqrt(1 - (1-mu*mu)*inv);
        directions[i] = glm::vec4((1-reflectance) * glm::exp(-tau / inside), reflectance);
    }

    // Integrate in projected solid angle. Below critical elevation every
    // internal ray returns. In the escape cone use Snell's differential
    // muInside d(muInside) = muOutside d(muOutside) / eta^2.
    const double critical = std::sqrt(1-inv);
    glm::dvec3 transmission(0), internal(0);
    double reflection = 0;
    constexpr int steps = 4096;
    for (int i = 0; i < steps; ++i) {
        const double mu = (i + 0.5) / steps;
        const double inside = std::sqrt(1 - (1-mu*mu)*inv);
        const double weight = 2*mu / steps;
        const auto f = sample(float(mu));
        reflection += weight * f.a;
        transmission += weight * glm::dvec3(f);
        internal += weight * (inv * double(f.a) * glm::exp(-2.0*tau / inside)
                            + (1-inv) * glm::exp(-2.0*tau / (critical*mu)));
    }
    mean = glm::vec4(transmission, inv);
    recycle = glm::vec4(internal, eta);
    return float(reflection);
}

glm::vec4 FilmTable::sample(float cosine) const {
    const float x = std::sqrt(std::clamp(cosine, 0.f, 1.f)) * (count - 1);
    const int i = std::min(int(x), count-2);
    return glm::mix(directions[i], directions[i+1], x - float(i));
}

const FilmTable& FilmCache::update(const WaterFilm& film) {
    film.validate();
    if (film.coverage > 0 && (!previous || previous->roughness != film.roughness ||
            previous->ior != film.ior || previous->thickness != film.thickness ||
            previous->absorption != film.absorption)) {
        reflection = response.integrate(film);
        previous = film;
    }
    response.settings = parameters(film);
    return response;
}

} // namespace cosmic
