#include "TextileMotion.hpp"

#include <Simulation/Cloth.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace sponza {
namespace {
using cosmic::simulation::ClothPatch;
using cosmic::simulation::ClothPlane;
using cosmic::simulation::ClothMaterial;
using glm::vec2;
using glm::vec3;
using glm::mat3;

struct Cubic {
    std::array<uint32_t,4> sample;
    glm::vec4 weights;
    Cubic(uint32_t column, uint32_t spacing, uint32_t width) {
        const auto i = column/spacing;
        sample = {i ? i-1 : 0,i,std::min(i+1,width-1),std::min(i+2,width-1)};
        const float u = float(column%spacing)/spacing;
        const float u2 = u*u, u3 = u2*u;
        weights = 0.5f*glm::vec4(-u+2*u2-u3,2-5*u2+3*u3,u+4*u2-3*u3,-u2+u3);
    }
    vec3 evaluate(const vec3* values, size_t stride) const {
        return values[sample[0]*stride]*weights.x + values[sample[1]*stride]*weights.y +
               values[sample[2]*stride]*weights.z + values[sample[3]*stride]*weights.w;
    }
};

mat3 frame(vec3 du, vec3 dv) {
    auto n = glm::cross(dv,du);
    if (glm::dot(n,n)<1.e-16f || glm::dot(du,du)<1.e-16f) return mat3(1);
    auto u = glm::normalize(du);
    n = glm::normalize(n);
    return {u,glm::cross(u,n),n};
}

ClothMaterial material(bool canopy) {
    ClothMaterial m;
    if (canopy) {
        m.massPerArea = 0.235f;
        m.bending = {0.003f,0.004f};
        m.stretch = {3200,5100};
        m.pressure = 0.82f; // openwork
    }
    return m;
}

// The physical and render grids sample the same parameterization. Keep
// pinned seams on both, even when the high grid is much denser.
std::vector<vec3> grid(std::span<const cosmic::Vertex> source, Panel p, uint32_t sx, uint32_t sy) {
    if (source.size() != uint64_t(p.columns)*p.rows || p.columns < 2 || p.rows < 3 ||
        (p.columns-1)%sx || (p.rows-1)%sy)
        throw std::invalid_argument("Cloth grid does not match the panel geometry");
    std::vector<vec3> points;
    for (uint32_t j = 0; j < p.rows; j += sy)
        for (uint32_t i = 0; i < p.columns; i += sx)
            points.push_back(source[j*p.columns+i].position);
    return points;
}

struct Relief {
    vec3 offset;
    vec3 normal;
};
} // namespace

struct TextileMotion::Patch {
    Panel panel;
    uint32_t width, height;
    ClothPatch cloth;
    std::vector<Cubic> horizontal, vertical;
    std::vector<vec3> lattice, rows, smooth, field;
    std::vector<Relief> detail;
    std::vector<cosmic::DeformedVertex> vertices;
    std::vector<glm::vec4> phase;
    vec3 flow;
    float speed;
    uint64_t tick{};

    Patch(std::span<const cosmic::Vertex> source, Panel p, vec2 wind, uint32_t sx, uint32_t sy)
        : panel(p), width((p.columns-1)/sx+1), height((p.rows-1)/sy+1),
          cloth(width,height,grid(source,p,sx,sy),p.canopy,material(p.canopy)),
          lattice(width*height), rows(size_t(p.columns)*height), smooth(source.size()), field(lattice.size()),
          detail(source.size()), vertices(source.size()), phase(lattice.size()),
          flow(glm::transpose(mat3(p.world))*vec3(wind.x,0,wind.y)), speed(glm::length(flow)) {
        for (uint32_t i = 0; i < p.columns; ++i) horizontal.emplace_back(i,sx,width);
        for (uint32_t j = 0; j < p.rows; ++j) vertical.emplace_back(j,sy,height);
        reconstruct(cloth.bind());
        // Retain the authored high-frequency displacement and shading
        // normal in local tangent frames. A fold should turn with the wind.
        for (uint32_t j = 0; j < p.rows; ++j) {
            for (uint32_t i = 0; i < p.columns; ++i) {
                const auto k = j*p.columns+i;
                detail[k].offset = glm::transpose(basis(i,j,[&](auto n) { return smooth[n]; })) *
                                   (source[k].position-smooth[k]);
                detail[k].normal = glm::transpose(basis(i,j,[&](auto n) { return source[n].position; })) *
                                   source[k].normal;
                vertices[k] = {source[k].position,source[k].normal};
            }
        }
        // Spatial phases for two scales of advected turbulence in the
        // courtyard. World coordinates keep nearby patches correlated.
        for (size_t i = 0; i < field.size(); ++i) {
            const auto v = vec3(p.world*glm::vec4(cloth.bind()[i],1));
            const float broad = glm::dot(v,vec3(0.82f,-1.47f,0.66f));
            const float fine = glm::dot(v,vec3(-3.45f,5.1f,2.1f));
            phase[i] = {std::cos(broad),std::sin(broad),std::cos(fine),std::sin(fine)};
        }
    }

    mat3 basis(uint32_t i, uint32_t j, auto position) const {
        const auto w = panel.columns, k = j*w+i;
        auto du = position(i+1 < w ? k+1 : k) - position(i ? k-1 : k);
        auto dv = position(j+1 < panel.rows ? k+w : k) - position(j ? k-w : k);
        return frame(du,dv);
    }

    void reconstruct(std::span<const vec3> points) {
        const auto w = panel.columns;
        for (uint32_t j = 0; j < height; ++j)
            for (uint32_t i = 0; i < w; ++i)
                rows[j*w+i] = horizontal[i].evaluate(&points[j*width],1);
        for (uint32_t j = 0; j < panel.rows; ++j)
            for (uint32_t i = 0; i < w; ++i)
                smooth[j*w+i] = vertical[j].evaluate(&rows[i],w);
    }

    void integrate() {
        constexpr std::array<ClothPlane,1> arcade{{{{0,0,1},-0.155f,0.44f}}};
        const double t = (double(tick)+0.5)/cloth.frequency;
        const double a = t*(1.9+0.38*speed), b = t*(7.2+0.72*speed);
        const float pulse = 0.79f+0.19f*float(std::sin(t*1.63))+0.12f*float(std::sin(t*3.13));
        const vec2 w0(float(std::sin(a)),float(-std::cos(a)));
        const vec2 w1(float(std::sin(b)),float(-std::cos(b)));
        const float turnOn = float(std::min(1.0,2.4*t));
        const float shelter = panel.canopy ? 0.91f : 0.64f;
        const vec3 side(-flow.z,0,flow.x);
        for (size_t i = 0; i < field.size(); ++i) {
            const auto v = phase[i];
            const float broad = w0.x*v.x+w0.y*v.y, fine = w1.x*v.z+w1.y*v.w;
            const auto eddy = side*(0.24f*broad+0.12f*fine);
            auto wind = (pulse+0.17f*broad+0.12f*fine)*flow + eddy;
            wind.y = speed*((panel.canopy ? 0.34f : 0.15f)*broad + 0.19f*fine);
            // The upper arcade shelters fabric on its downwind face.
            if (!panel.canopy && wind.z < 0) wind.z *= 0.43f;
            field[i] = wind*(shelter*turnOn);
        }
        cloth.advance(field,{0,-9.80665f,0},panel.canopy ? std::span<const ClothPlane>() : std::span(arcade));
        ++tick;
    }

    void evaluate(double seconds) {
        const double time = seconds*cloth.frequency;
        const auto last = uint64_t(std::ceil(time-1e-8));
        if (last < tick || last-tick > 32*cloth.frequency) {
            // Seeking across a long idle interval must have bounded cost.
            // Reconstruct from the last four seconds of the same wind.
            cloth.reset();
            tick = last > 32*cloth.frequency ? last-4*cloth.frequency : 0;
        }
        while (tick < last) integrate();
        const float lag = std::clamp(float(double(last)-time),0.f,1.f);
        for (size_t i = 0; i < lattice.size(); ++i)
            lattice[i] = glm::mix(cloth.positions()[i],cloth.previous()[i],lag);
        reconstruct(lattice);
        const auto w = panel.columns;
        for (uint32_t j = 1; j < panel.rows-uint32_t(panel.canopy); ++j) {
            for (uint32_t i = 0; i < w; ++i) {
                const auto k = j*w+i;
                const auto f = basis(i,j,[&](auto n) { return smooth[n]; });
                vertices[k].position = smooth[k]+f*detail[k].offset;
            }
        }
        for (uint32_t j = 0; j < panel.rows; ++j) {
            for (uint32_t i = 0; i < w; ++i) {
                const auto k = j*w+i;
                const auto f = basis(i,j,[&](auto n) { return vertices[n].position; });
                vertices[k].normal = glm::normalize(f*detail[k].normal);
            }
        }
    }
};

TextileMotion::TextileMotion(const cosmic::DeformationLayout& layout, std::span<const Panel> panels, vec2 breeze) {
    if (!(glm::length(breeze) > 0 && glm::length(breeze) <= 12))
        throw std::invalid_argument("Cloth needs a courtyard breeze of 0..12 m/s");
    patches.reserve(panels.size());
    for (const auto& p : panels)
        patches.emplace_back(layout.rest(p.primitive),p,breeze,p.canopy ? 4u : 3u,p.canopy ? 4u : 3u);
}

TextileMotion::~TextileMotion() = default;

void TextileMotion::evaluate(size_t index, double seconds) {
    patches[index].evaluate(seconds);
}

void TextileMotion::append(std::vector<cosmic::PoseUpdate>& edits, bool reset) const {
    for (const auto& p : patches) {
        if (reset) edits.push_back({p.panel.primitive});
        else edits.push_back({p.panel.primitive,std::span(p.vertices)});
    }
}

uint32_t TextileMotion::particleCount() const {
    uint32_t count = 0;
    for (const auto& p : patches) count += uint32_t(p.lattice.size());
    return count;
}

} // namespace sponza
