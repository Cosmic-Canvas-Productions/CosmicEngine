#include "Emitters.hpp"
#include "Lighting.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace cosmic {

void validateEmitterRange(const EmitterRange& mesh, size_t triangleCount) {
    if (!mesh.count || mesh.first > triangleCount || mesh.count > triangleCount-mesh.first ||
        mesh.count > UINT32_MAX-mesh.first || !(mesh.area > 0 && std::isfinite(mesh.area)))
        throw std::invalid_argument("Invalid emissive triangle range");
    const auto& g = mesh.guide;
    uint32_t previous = 0;
    float area = 0;
    for (int k = 0; k < 4; ++k) {
        if (g.end[k] < previous || g.end[k] > mesh.count || !(g.areas[k] >= 0) ||
            (k > 0 && (g.areas[k-1] > 0) != (g.end[k] != previous)) ||
            !std::isfinite(g.x[k]) || !std::isfinite(g.y[k]) || !std::isfinite(g.z[k]) ||
            !std::isfinite(g.offset[k]))
            throw std::invalid_argument("Invalid directional emitter group");
        area += g.areas[k];
        previous = g.end[k];
    }
    if (g.end.x ? (!(area < mesh.area) || (g.areas.w > 0) != (previous < mesh.count))
                : (previous != 0 || (area != 0 && area != mesh.area)))
        throw std::invalid_argument("Invalid directional emitter area");
}

void validateEmitter(const PointLight& light, std::span<const LightTriangle> triangles) {
    const auto& mesh = light.mesh;
    const auto& g = mesh.guide;
    validateEmitterRange(mesh,triangles.size());
    const auto source = triangles.subspan(mesh.first,mesh.count);
    const glm::dvec3 center(light.position);
    if (!(light.sourceRadius >= .001f && light.sourceRadius <= 1e5f && std::isfinite(glm::dot(center,center))))
        throw std::invalid_argument("Invalid emissive bounds");
    // Tolerate rounding of the bounding sphere center far from the origin.
    const double radius = light.sourceRadius*1.00001 + glm::length(center)*1.2e-7 + 1e-7;
    const auto enclosed = [radius](glm::dvec3 p) { return glm::dot(p,p) <= radius*radius; };
    struct Mass { double area{}, probability{}; uint32_t terms{}; };
    std::vector<Mass> mass;
    double total = 0;
    uint32_t start = 0;
    for (int k = g.end.x ? 0 : 4; k <= 4; ++k) {
        const auto end = k < 4 ? g.end[k] : mesh.count;
        const auto count = end-start;
        mass.assign(count,{});
        double sum = 0, offset = 0;
        glm::dvec3 facing(0);
        for (uint32_t j = 0; j < count; ++j) {
            const auto& t = source[start+j];
            const glm::dvec3 a = glm::dvec3(t.a)-center, u(t.u), v(t.v);
            const auto normal = glm::cross(t.u,t.v);
            const auto length2 = glm::dot(normal,normal);
            if (!(std::isnormal(length2) && enclosed(a) && enclosed(a+u) && enclosed(a+v)))
                throw std::invalid_argument("Invalid emissive triangle or bounding sphere");
            if (!(t.threshold >= 0 && t.threshold <= 1) || t.alternate >= count)
                throw std::invalid_argument("Invalid emissive triangle alias");
            const auto oriented = .5*glm::cross(u,v);
            mass[j].area = glm::length(oriented);
            if (!(mass[j].area > 0)) throw std::invalid_argument("Degenerate emissive triangle");
            sum += mass[j].area;
            facing += oriented;
            offset -= glm::dot(oriented,a);
            mass[j].probability += t.threshold;
            mass[t.alternate].probability += 1.-t.threshold;
            ++mass[t.alternate].terms;
        }
        // Each alias column has unit mass. Moving its residual to a
        // different face can bias every light sample without going OOB.
        for (const auto& face : mass) {
            const double expected = count*face.area/sum;
            const double tolerance = 2e-6*expected + 6e-8*(1.+face.terms);
            if (std::abs(face.probability-expected) > tolerance)
                throw std::invalid_argument("Inconsistent emissive triangle probabilities");
        }
        if (g.end.x && k && std::abs(sum-g.areas[k-1]) > 2e-6*sum)
            throw std::invalid_argument("Inconsistent emissive group area");
        if (k < 4 && (glm::length(facing-glm::dvec3(g.x[k],g.y[k],g.z[k])) > 2e-6*sum ||
                      std::abs(offset-g.offset[k]) > 2e-6*sum*radius))
            throw std::invalid_argument("Inconsistent emissive group orientation");
        total += sum;
        start = end;
    }
    if (std::abs(total-mesh.area) > 2e-6*total)
        throw std::invalid_argument("Inconsistent emissive surface area");
}

void EmitterGeometry::add(uint32_t primitive, MeshRange range, std::span<const Vertex> vertices,
                          std::span<const uint32_t> indices) {
    if (!range.indexCount || range.indexCount%3 || range.firstIndex > indices.size() ||
        range.indexCount > indices.size()-range.firstIndex)
        throw std::invalid_argument("Invalid emitting mesh range");
    std::vector<glm::vec3> positions;
    positions.reserve(range.indexCount);
    for (auto index : indices.subspan(range.firstIndex,range.indexCount)) {
        if (index >= vertices.size()) throw std::invalid_argument("Invalid emitting triangle index");
        positions.push_back(vertices[index].position);
    }
    local.insert_or_assign(primitive,std::move(positions));
}

namespace {
// Walker alias entries retain a uniform residual on each side of the
// threshold. The GPU uses that residual as one barycentric coordinate.
void distribution(std::span<LightTriangle> triangles, std::span<double> areas, double total) {
    std::vector<uint32_t> small, large;
    for (uint32_t i = 0; i < areas.size(); ++i) {
        areas[i] *= double(areas.size())/total;
        (areas[i] < 1 ? small : large).push_back(i);
        triangles[i].threshold = 1;
        triangles[i].alternate = i;
    }
    while (!small.empty() && !large.empty()) {
        auto lo = small.back(), hi = large.back();
        small.pop_back();
        large.pop_back();
        triangles[lo].threshold = static_cast<float>(std::clamp(areas[lo],0.,1.));
        triangles[lo].alternate = hi;
        areas[hi] -= 1-areas[lo];
        (areas[hi] < 1 ? small : large).push_back(hi);
    }
}

// Extract up to four dominant, co-oriented groups. Each group is sampled
// by true triangle area. The remaining triangles form a fifth group with
// equal support in every direction. This keeps small curved details in
// the distribution even for a luminaire with very large flat panels.
EmitterGuide partition(std::span<LightTriangle> mesh, std::span<double> areas, double total, glm::vec3 center) {
    EmitterGuide result{};
    size_t sorted = 0;
    for (int k = 0; k < 4; ++k) {
        size_t first = sorted;
        if (mesh.size() >= 4 && first < mesh.size()) {
            auto axis = [&](size_t i) {
                return glm::normalize(glm::cross(glm::dvec3(mesh[i].u),glm::dvec3(mesh[i].v)));
            };
            auto start = areas.begin()+first;
            size_t largest = std::max_element(start,areas.end())-areas.begin();
            if (areas[largest] >= 0.015*total) {
                auto reference = axis(largest);
                double sum = 0, offset = 0;
                glm::dvec3 projected(0);
                for (size_t i = first; i < mesh.size(); ++i) {
                    auto n = axis(i);
                    if (glm::dot(reference,n) < 0.985) continue;
                    sum += areas[i];
                    projected += areas[i]*n;
                    offset += areas[i]*glm::dot(n,glm::dvec3(center)-glm::dvec3(mesh[i].a));
                    std::swap(areas[sorted],areas[i]);
                    std::swap(mesh[sorted],mesh[i]);
                    ++sorted;
                }
                result.x[k] = float(projected.x);
                result.y[k] = float(projected.y);
                result.z[k] = float(projected.z);
                result.offset[k] = float(offset);
                if (k > 0) result.areas[k-1] = float(sum);
                distribution(mesh.subspan(first,sorted-first),areas.subspan(first,sorted-first),sum);
            }
        }
        result.end[k] = uint32_t(sorted);
    }
    if (sorted < mesh.size()) {
        // Sum the actual tail instead of subtracting nearly equal numbers
        // when a source has tiny emitting details.
        double remainder = std::accumulate(areas.begin()+sorted,areas.end(),0.);
        result.areas.w = float(remainder);
        distribution(mesh.subspan(sorted),areas.subspan(sorted),remainder);
    }
    return result;
}

// Both manual sources and authored surfaces use the same transformed
// triangles, area probabilities and orientation guides. A material set
// supplies luminance per square metre instead of constant instance flux.
template<class Lookup>
MeshLights extractLights(RenderScene& scene,glm::vec3 intensity,float range,Lookup lookup,
                         std::span<const glm::vec3> radiance={}) {
    MeshLights result;
    result.sceneId = scene.id();
    result.revision = scene.emissionRevision();
    std::vector<const Draw*> draws;
    for (const auto& draw : scene.draws())
        if (draw.emissive && !draw.hidden) draws.push_back(&draw);
    std::ranges::sort(draws,[](const Draw* a, const Draw* b) {
        if (a->instanceSlot != b->instanceSlot) return a->instanceSlot < b->instanceSlot;
        return a->primitiveIndex < b->primitiveIndex;
    });
    std::vector<double> areas;
    for (size_t j = 0; j < draws.size();) {
        const auto slot = draws[j]->instanceSlot;
        const auto& transform = scene.records()[slot].world;
        const auto first = result.triangles.size();
        glm::vec3 minimum(1e30f), maximum(-1e30f);
        double total = 0;
        glm::dvec3 power(0);
        areas.clear();
        do {
            const auto& draw = *draws[j++];
            const auto positions = lookup(draw);
            double sectionArea = 0;
            const auto* layout = scene.deformation();
            const auto* part = layout ? layout->section(draw.primitiveIndex) : nullptr;
            const auto pose = part ? scene.posedSection(draw.primitiveIndex) : std::span<const Vertex>{};
            auto point = [&](size_t i) {
                auto p = part ? pose[part->indices.at(i)-part->firstVertex].position : positions(i);
                return glm::vec3(transform*glm::vec4(p,1));
            };
            for (size_t i = 0; i < draw.mesh.indexCount; i += 3) {
                const auto a = point(i), b = point(i+1), c = point(i+2);
                const auto u = b-a, v = c-a;
                const double area = 0.5*glm::length(glm::cross(glm::dvec3(u),glm::dvec3(v)));
                if (!std::isfinite(area)) throw std::invalid_argument("Invalid emissive transform");
                if (area <= 1e-14) continue;
                minimum = glm::min(minimum,glm::min(a,glm::min(b,c)));
                maximum = glm::max(maximum,glm::max(a,glm::max(b,c)));
                total += area;
                sectionArea += area;
                areas.push_back(area);
                result.triangles.push_back({a,0,u,0,v,0});
            }
            if (!radiance.empty()) power += glm::dvec3(radiance[draw.materialIndex])*sectionArea;
        } while (j < draws.size() && draws[j]->instanceSlot == slot);
        if (areas.empty()) continue;
        if (result.triangles.size() > UINT32_MAX || total > 1e20)
            throw std::length_error("Emitting mesh exceeds the light buffer range");
        const auto center = (minimum+maximum)*0.5f;
        const auto guide = partition(std::span(result.triangles).subspan(first),areas,total,center);
        const float radius = std::max(0.001f,glm::length(maximum-minimum)*0.5f);
        // One uniform diffuse emitter per object. Summing radiance
        // times world-space area conserves total flux across sections.
        if (!radiance.empty()) {
            intensity = glm::vec3(power*.25);
            range = std::max(radius,32.f);
        }
        result.sources.push_back({center,range,intensity,radius,
                                  {uint32_t(first),uint32_t(areas.size()),slot,float(total),guide}});
    }
    return result;
}

} // namespace

MeshLights EmitterGeometry::build(RenderScene& scene, glm::vec3 intensity, float range) const {
    return extractLights(scene,intensity,range,[&](const Draw& draw) {
        auto found = local.find(draw.primitiveIndex);
        if (found == local.end() || found->second.size()!=draw.mesh.indexCount)
            throw std::invalid_argument("Missing or mismatched CPU geometry for emissive primitive");
        return [p=found->second.data()](size_t i) {return p[i];};
    });
}

MaterialLights::MaterialLights(std::vector<glm::vec3> radiance,Geometry source)
    : geometry(std::move(source)),colors(std::move(radiance)) {
    if (!geometry || colors.empty()) throw std::invalid_argument("Missing material light data");
    for (auto color : colors)
        if (!glm::all(glm::greaterThanEqual(color,glm::vec3(0))) ||
            !glm::all(glm::lessThanEqual(color,glm::vec3(1e6f))))
            throw std::invalid_argument("Invalid material radiance");
}

void MaterialLights::bind(RenderScene& scene,Lighting& view) {
    if (cached.sceneId!=scene.id() || cached.revision!=scene.emissionRevision()) {
        if (colors.size()!=scene.materials().size()) throw std::invalid_argument("Wrong emission table");
        cached=extractLights(scene,glm::vec3(0),0.f,[&](const Draw& draw) {
            const auto mesh=scene.records()[draw.instanceSlot].identity.z;
            const auto source=geometry(mesh,scene.primitive(draw.primitiveIndex).materialSlot);
            if (source.indices.size()!=draw.mesh.indexCount)
                throw std::invalid_argument("Mismatched emitting mesh section");
            return [source](size_t i) {
                const auto vertex=source.indices[i];
                if (vertex>=source.vertices.size()) throw std::invalid_argument("Invalid emitting vertex");
                return source.vertices[vertex].position;
            };
        },colors);
    }
    if (cached.sources.empty()) return;
    if (view.points.size()+cached.sources.size()>LightGrid::capacity)
        throw std::length_error("The scene supports 64 local lights including visible emitting objects");
    if (view.emitterScene || !view.triangles.empty() ||
        std::ranges::any_of(view.points,[](const PointLight& light){return light.mesh.count!=0;}))
        throw std::invalid_argument("Already bound mesh lights for this view");
    combined.assign(view.points.begin(),view.points.end());
    for (auto light : cached.sources) {
        light.intensity*=view.emissionScale;
        // Bound influence at roughly 0.01 lux for the brightest channel.
        const float peak=std::max({light.intensity.x,light.intensity.y,light.intensity.z});
        light.range=std::min(1e5f,std::max(light.range,light.sourceRadius+10*std::sqrt(peak)));
        combined.push_back(light);
    }
    cached.bind(view);
    view.points=combined;
}

} // namespace cosmic
