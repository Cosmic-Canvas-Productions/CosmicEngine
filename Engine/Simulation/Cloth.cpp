#include "Cloth.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::simulation {
namespace {
using glm::vec3;

bool finite(vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

vec3 unit(vec3 d, vec3 fallback) {
    const float s = glm::dot(d,d);
    return s > 1e-16f ? d / std::sqrt(s) : fallback;
}

// A moving tangent basis transports rest curvature without locking folds
// to their original orientation in the world.
glm::mat3 basis(const std::vector<vec3>& points, uint32_t i, uint32_t w, uint32_t h) {
    const auto col = i%w, row = i/w;
    const auto du = points[col+1<w ? i+1 : i]-points[col ? i-1 : i];
    const auto dv = points[row+1<h ? i+w : i]-points[row ? i-w : i];
    const auto u = unit(du,{1,0,0});
    const auto n = unit(glm::cross(dv,u),{0,0,1});
    return {u,glm::cross(u,n),n};
}
} // namespace

ClothPatch::ClothPatch(uint32_t columns, uint32_t rows, std::span<const vec3> source, bool pinLastRow, ClothMaterial m)
    : width(columns), height(rows) {
    if (width < 2 || height < 3 || source.size() != uint64_t(width)*height || source.size() > UINT32_MAX ||
        !std::ranges::all_of(source,[](vec3 p) { return finite(p); }))
        throw std::invalid_argument("Cloth needs a finite regular grid with at least two columns and three rows");
    for (float s : {m.massPerArea,m.stretch.x,m.stretch.y,m.shear,m.bending.x,m.bending.y,
                    m.damping,m.pressure,m.skinFriction})
        if (!std::isfinite(s) || s < 0.f) throw std::invalid_argument("Invalid cloth material");
    if (m.massPerArea <= 0 || m.stretch.x <= 0 || m.stretch.y <= 0)
        throw std::invalid_argument("Cloth needs mass and tensile stiffness");
    decay = std::exp(-m.damping*step);
    constexpr float airDensity = 1.225f;
    pressure = 0.5f*airDensity*m.pressure;
    friction = 0.5f*airDensity*m.skinFriction;
    rest.assign(source.begin(),source.end());
    inverseMass.resize(rest.size());
    force.resize(rest.size());
    reset();

    // Distribute each rest triangle's mass equally to its corners before
    // fixing boundaries. This also handles the nonuniform hem and folds.
    auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
        const float area = 0.5f*glm::length(glm::cross(rest[b]-rest[a],rest[c]-rest[a]));
        if (!(area > 1e-10f) || !std::isfinite(area)) throw std::invalid_argument("Degenerate cloth cell");
        float share = m.massPerArea * area / 3.f;
        mass += share*3.f;
        inverseMass[a] += share;
        inverseMass[b] += share;
        inverseMass[c] += share;
    };
    for (uint32_t j = 1; j < height; ++j)
        for (uint32_t i = 1; i < width; ++i) {
            uint32_t c = j*width+i, a = c-width-1;
            triangle(a,c-1,c);
            triangle(a,c,a+1);
        }
    for (uint32_t i = 0; i < rest.size(); ++i)
        inverseMass[i] = i<width || (pinLastRow && i>=rest.size()-width) ? 0.f : 1.f/inverseMass[i];

    // Small-step XPBD, one projection per constraint per substep. Each
    // multiplier starts at zero. At fixed dt the inverse denominator and
    // mass products in -C/(sum(w*grad^2) + compliance/dt^2) are constant.
    auto edge = [&](std::vector<Edge>& store, uint32_t a, uint32_t b, float k) {
        const float wa = inverseMass[a], wb = inverseMass[b];
        if (wa+wb == 0 || k == 0) return;
        const float denom = wa+wb+1.f/(k*step*step);
        store.push_back({a,b,glm::distance(rest[a],rest[b]),wa/denom,wb/denom});
    };
    auto curvature = [&](uint32_t i, uint32_t stride, float rigidity, float spacing, float extent) {
        if (rigidity == 0) return;
        const auto d = rest[i-stride] - 2.f*rest[i] + rest[i+stride];
        const auto target = glm::transpose(basis(rest,i,width,height))*d;
        // E = B * area * |second difference / spacing^2|^2 / 2.
        const float k = rigidity * extent / (spacing*spacing*spacing);
        const vec3 w(inverseMass[i-stride],-2*inverseMass[i],inverseMass[i+stride]);
        const float sum = w.x-2.f*w.y+w.z;
        if (sum > 0) curves.push_back({i,stride,target,w/(sum+1.f/(k*step*step))});
    };
    for (uint32_t j = 0; j < height; ++j) {
        for (uint32_t i = 0; i < width; ++i) {
            const uint32_t a = j*width+i;
            const float dx = glm::distance(rest[a],rest[i+1 < width ? a+1 : a-1]);
            const float dy = glm::distance(rest[a],rest[j+1 < height ? a+width : a-width]);
            const float ex = i && i+1<width ? dx : 0.5f*dx;
            const float ey = j && j+1<height ? dy : 0.5f*dy;
            if (i+1 < width) edge(stretch,a,a+1,m.stretch.x*ey/dx);
            if (j+1 < height) edge(stretch,a,a+width,m.stretch.y*ex/dy);
            if (i+1 < width && j+1 < height) {
                edge(shear,a,a+width+1,m.shear);
                edge(shear,a+1,a+width,m.shear);
            }
            if (i && i+1<width) curvature(a,1,m.bending.x,dx,ey);
            if (j && j+1<height) curvature(a,width,m.bending.y,dy,ex);
        }
    }
    // Long-range attachment constraints limit accumulated tensile drift
    // without replacing slack by springs to the bind pose.
    for (uint32_t i = 0; i < width; ++i)
        for (uint32_t side = 0; side <= uint32_t(pinLastRow); ++side) {
            const uint32_t a = side ? (height-1)*width+i : i;
            float length = 0;
            uint32_t b = a;
            for (uint32_t j = 1; j < height; ++j) {
                const uint32_t c = side ? b-width : b+width;
                length += glm::distance(rest[b],rest[c]);
                if (inverseMass[c]) tethers.push_back({c,a,1.008f*length});
                b = c;
            }
        }
}

void ClothPatch::reset() {
    x = prior = rest;
    v.assign(rest.size(),vec3(0));
    reverse = false;
}

void ClothPatch::predict(std::span<const vec3> air, vec3 gravity) {
    std::ranges::fill(force,vec3(0));
    // Two-sided pressure on the projected area of each moving triangle.
    // Relative velocity is evaluated at the centroid. Share the resultant
    // equally to preserve total force and moment for a uniform field.
    auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
        const auto cross = glm::cross(x[b]-x[a],x[c]-x[a]);
        const float twiceArea = glm::length(cross);
        if (twiceArea <= 1e-10f) return;
        const auto normal = cross/twiceArea;
        const auto wind = air.size() == 1 ? air[0] : (air[a]+air[b]+air[c])*(1.f/3);
        const auto fluid = wind - (v[a]+v[b]+v[c])*(1.f/3);
        const float u = glm::dot(normal,fluid);
        const auto tangent = fluid-u*normal;
        const auto share = (pressure*u*normal + friction*tangent) * ((1.f/6)*twiceArea*glm::length(fluid));
        force[a] += share;
        force[b] += share;
        force[c] += share;
    };
    if (pressure+friction > 0) {
        for (uint32_t j = 1; j < height; ++j)
            for (uint32_t i = 1; i < width; ++i) {
                uint32_t c = j*width+i, a = c-width-1;
                triangle(a,c-1,c);
                triangle(a,c,a+1);
            }
    }
    prior.swap(x);
    for (size_t i = 0; i < x.size(); ++i) {
        if (inverseMass[i]) {
            const auto dv = (gravity+force[i]*inverseMass[i])*step;
            x[i] = prior[i] + step*(v[i]*decay+dv);
        } else x[i] = rest[i];
    }
}

void ClothPatch::project() {
    // Lag the co-rotating frame for this local projection. Alternate sweep
    // direction across steps to avoid preferentially pulling one corner.
    auto bend = [&](const Curve& c) {
        const auto t = c.center, s = c.stride;
        const auto desired = basis(x,t,width,height)*c.target;
        const auto correction = desired - ((x[t-s]-x[t]) + (x[t+s]-x[t]));
        x[t-s] += c.weights.x*correction;
        x[t] += c.weights.y*correction;
        x[t+s] += c.weights.z*correction;
    };
    auto distance = [&](const Edge& e) {
        const auto d = x[e.b]-x[e.a];
        const float square = glm::dot(d,d);
        if (square < 1e-16f) return;
        const auto delta = (1.f - e.length/std::sqrt(square))*d;
        x[e.a] += e.wa*delta;
        x[e.b] -= e.wb*delta;
    };
    auto sweep = [&](const auto& range, auto solve) {
        if (reverse) std::for_each(range.rbegin(),range.rend(),solve);
        else std::for_each(range.begin(),range.end(),solve);
    };
    sweep(curves,bend);
    sweep(shear,distance);
    sweep(stretch,distance);
    for (const auto& t : tethers) {
        const auto d = x[t.particle]-x[t.anchor];
        const auto square = glm::dot(d,d);
        if (square > t.limit*t.limit) x[t.particle] = x[t.anchor]+d*(t.limit/std::sqrt(square));
    }
    reverse = !reverse;
}

void ClothPatch::advance(std::span<const vec3> air, vec3 gravity, std::span<const ClothPlane> contacts) {
    if ((air.size() != 1 && air.size() != x.size()) || !finite(gravity) ||
        !std::ranges::all_of(air,[](vec3 p) { return finite(p); }))
        throw std::invalid_argument("Cloth needs finite gravity and one air velocity or one per particle");
    for (const auto& c : contacts)
        if (!finite(c.normal) || std::abs(glm::dot(c.normal,c.normal)-1.f) > 1e-4f ||
            !std::isfinite(c.offset) || !std::isfinite(c.friction) || c.friction < 0)
            throw std::invalid_argument("Invalid cloth collision plane");

    predict(air,gravity);
    project();
    for (const auto& c : contacts) {
        for (size_t i = 0; i < x.size(); ++i) {
            const float depth = c.offset-glm::dot(c.normal,x[i]);
            if (depth <= 0 || !inverseMass[i]) continue;
            x[i] += depth*c.normal;
            const auto d = x[i]-prior[i];
            const auto slip = d-glm::dot(c.normal,d)*c.normal;
            x[i] -= slip*std::min(1.f,c.friction*depth/std::max(1e-9f,glm::length(slip)));
        }
    }
    for (size_t i = 0; i < x.size(); ++i) v[i] = (x[i]-prior[i])*float(frequency);
}

} // namespace cosmic::simulation
