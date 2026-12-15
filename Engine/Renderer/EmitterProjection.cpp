#include "EmitterProjection.hpp"
#include <Assets/TriangleHierarchy.hpp>
#include <stdexcept>

#include <algorithm>
#include <array>
#include <cmath>

namespace cosmic {
namespace {
using Vector = glm::dvec3;

struct Kernel {
    Vector center{}, axis{}, diagonal{}, mixed{};
    double area{};
    // Sample the fit error on all nonzero directions of a 3x3x3 grid.
    std::array<double,26> projected{};

    static const std::array<Vector,26>& probes() {
        static const auto samples = [] {
            std::array<Vector,26> d;
            size_t i = 0;
            for (int x = -1; x <= 1; ++x)
                for (int y = -1; y <= 1; ++y)
                    for (int z = -1; z <= 1; ++z)
                        if (x || y || z) d[i++] = glm::normalize(Vector(double(x),double(y),double(z)));
            return d;
        }();
        return samples;
    }

    bool add(const LightTriangle& t, const PointLight& source, bool residual) {
        const auto a = Vector(t.a)-Vector(source.position);
        const auto u = Vector(t.u), v = Vector(t.v);
        const auto change = .5*glm::cross(u,v);
        const double weight = glm::length(change);
        const double bound = double(source.sourceRadius)*1.0001+1e-6;
        auto inside = [bound](Vector p) { return glm::dot(p,p) <= bound*bound; };
        if (!(weight > 0) || !inside(a) || !inside(a+u) || !inside(a+v)) return false;
        center += (a + (u+v)/3.)*weight;
        axis += change;
        area += weight;
        if (residual) {
            const auto n = change/weight;
            diagonal += change*n;
            mixed += change*Vector(n.y,n.z,n.x);
            const auto& d = probes();
            for (size_t j = 0; j < d.size(); ++j)
                projected[j] += std::max(0., glm::dot(change,d[j]));
        }
        return true;
    }

    bool parallel() const {
        return glm::length(axis) >= .99999*area;
    }

    bool fitTail(EmitterProjection& output) const {
        if (area == 0) return true;
        output.tail = glm::vec4(center/area,0.f);
        if (parallel()) {
            output.linear = glm::vec4(axis,0.f);
            return true;
        }

        // Orthogonal projection of max(0,t) through Legendre degree two:
        // 3/32 + t/2 + 15 t^2/32. Integrate with area weights over the
        // actual triangle normals. Highly directional residuals retain the
        // triangle rule instead of leaking light into their back lobes.
        output.linear = glm::vec4(.5*axis,3.*area/32.);
        output.diagonal = glm::vec3((15./32.)*diagonal);
        output.mixed = glm::vec3((15./16.)*mixed);
        const auto& d = probes();
        for (size_t j = 0; j < d.size(); ++j) {
            const auto estimate = output.residualArea(glm::vec3(d[j]));
            if (std::abs(estimate-projected[j]) > .02*std::max(projected[j],.02*area)) return false;
        }
        return true;
    }
};
} // namespace

void EmitterProjection::accelerate(EmitterRange mesh, std::span<const LightTriangle> triangles,
                                   std::vector<EmitterNode>& nodes) {
    if (mesh.first > triangles.size() || mesh.count > triangles.size()-mesh.first)
        throw std::invalid_argument("Invalid emitter hierarchy range");
    firstNode = endNode = 0;
    if (mesh.count <= 8) return;
    if (triangles.size() > UINT32_MAX || nodes.size() > UINT32_MAX-triangles.size())
        throw std::length_error("Emissive geometry exceeds 32-bit addressing");

    std::vector<Bounds> bounds;
    bounds.reserve(mesh.count);
    for (const auto& t : triangles.subspan(mesh.first,mesh.count)) {
        const auto b = t.a+t.u, c = t.a+t.v;
        const auto lo = glm::min(t.a,glm::min(b,c)), hi = glm::max(t.a,glm::max(b,c));
        const auto pad = glm::max(glm::abs(lo),glm::abs(hi))*5e-7f + glm::vec3(1e-6f);
        bounds.push_back({lo-pad,hi+pad});
    }
    const auto tree = InstanceHierarchy::build(bounds);
    // Flatten in depth-first order. Collapse groups of at most four
    // triangles into one leaf, so a traversal never needs a local stack.
    std::vector<uint32_t> size(tree.nodes.size());
    size_t records = 0;
    for (size_t i = size.size(); i-- > 0;) {
        const auto& n = tree.nodes[i];
        size[i] = n.count ? 1u : size[n.first]+size[n.first+1];
        if (size[i] > 4) ++records;
    }
    records = 2*records+1;
    const auto start = triangles.size()+nodes.size();
    if (records > UINT32_MAX-start)
        throw std::length_error("Emissive hierarchy exceeds 32-bit addressing");
    nodes.resize(nodes.size()+records);
    uint32_t next = uint32_t(start);
    auto gather = [&](auto& self, uint32_t index, EmitterNode& leaf) -> void {
        const auto& n = tree.nodes[index];
        if (n.count) leaf.faces[leaf.count++] = mesh.first + n.first;
        else {
            self(self,n.first,leaf);
            self(self,n.first+1,leaf);
        }
    };
    auto flatten = [&](auto& self, uint32_t index) -> void {
        const auto& src = tree.nodes[index];
        auto& dst = nodes[next++ - triangles.size()];
        dst.lower = src.lower;
        dst.upper = src.upper;
        if (size[index] <= 4) gather(gather,index,dst);
        else {
            self(self,src.first);
            self(self,src.first+1);
        }
        dst.escape = next;
    };
    flatten(flatten,0);
    firstNode = uint32_t(start);
    endNode = next;
}

float EmitterProjection::residualArea(glm::vec3 d) const {
    return std::max(0.f, linear.w + glm::dot(d,glm::vec3(linear)) + glm::dot(d*d,glm::vec3(diagonal)) +
                         glm::dot(d*glm::vec3(d.y,d.z,d.x),glm::vec3(mixed)));
}

EmitterProjection EmitterProjection::fit(const PointLight& light, std::span<const LightTriangle> triangles) {
    EmitterProjection out;
    const auto& mesh = light.mesh;
    const auto& guide = mesh.guide;
    if (!mesh.count || mesh.first > triangles.size() || mesh.count > triangles.size()-mesh.first) return {};
    const auto region = triangles.subspan(mesh.first,mesh.count);
    double total = 0;
    uint32_t first = 0;
    for (int k = 0; k < 4; ++k) {
        const auto end = guide.end[k];
        if (end < first || end > mesh.count) return {};
        if (first == end) continue;
        Kernel group;
        for (; first < end; ++first)
            if (!group.add(region[first],light,false)) return {};
        const Vector expected(guide.x[k],guide.y[k],guide.z[k]);
        if (!group.parallel() || glm::length(group.axis-expected) > group.area*1e-4) return {};
        auto center = group.center/group.area;
        out.x[k] = float(center.x);
        out.y[k] = float(center.y);
        out.z[k] = float(center.z);
        total += group.area;
    }
    Kernel residual;
    for (; first < mesh.count; ++first)
        if (!residual.add(region[first],light,true)) return {};
    total += residual.area;
    if (std::abs(mesh.area-total) > total*1e-4 || !residual.fitTail(out)) return {};
    out.tail.w = 1;
    return out;
}

} // namespace cosmic
