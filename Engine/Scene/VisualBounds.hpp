#pragma once

#include "Session.hpp"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(COSMIC_SCALAR_TRANSFORMS)
#include <emmintrin.h>
#endif
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace cosmic::scene {

// An axis-aligned enclosure in the requested reference frame. Meshes
// counts instances, including repeated uses of the same mesh asset.
// The coordinates are meaningful only when meshes is nonzero.
struct VisualBounds {
    Bounds box{glm::vec3(0),glm::vec3(0)};
    uint32_t objects{}, meshes{};
};

namespace detail {

// Project intervals of three scaled basis vectors, including shear and
// reflections. Aligned frames skip the four identity products per mesh.
template<bool aligned>
class PlainProjection {
    glm::dmat3 inverse;
    glm::dvec3 origin;
    glm::dvec3 low{std::numeric_limits<double>::max()}, high{std::numeric_limits<double>::lowest()};

    glm::dvec3 project(glm::dvec3 value) const noexcept {
        if constexpr (aligned) return value;
        else return inverse*value;
    }
public:
    explicit PlainProjection(const glm::mat4& frame) noexcept
        : inverse(aligned ? glm::dmat3(1) : glm::inverse(glm::dmat3(frame))), origin(frame[3]) {}
    void include(const glm::mat4& world, const Bounds& box) noexcept {
        glm::dvec3 a = project(glm::dvec3(world[3])-origin), b = a;
        for (int i=0;i<3;++i) {
            const auto axis = project(glm::dvec3(world[i]));
            const auto lo = axis*double(box.lower[i]);
            const auto hi = axis*double(box.upper[i]);
            a += glm::min(lo,hi);
            b += glm::max(lo,hi);
        }
        low = glm::min(low,a);
        high = glm::max(high,b);
    }
    glm::dvec3 minimum() const noexcept { return low; }
    glm::dvec3 maximum() const noexcept { return high; }
};

#if (defined(__SSE2__) || defined(_M_X64)) && !defined(COSMIC_SCALAR_TRANSFORMS)
// Two double-precision projections in parallel. Preserve the same
// multiply/add order and subtract the pivot before changing axes.
template<bool aligned>
class VisualProjection {
    glm::dmat3 inverse;
    glm::dvec3 origin;
    __m128d minXY = _mm_set1_pd(std::numeric_limits<double>::max());
    __m128d maxXY = _mm_set1_pd(std::numeric_limits<double>::lowest());
    double minZ = std::numeric_limits<double>::max(), maxZ = std::numeric_limits<double>::lowest();

    __m128d xy(double x, double y, double z) const noexcept {
        if constexpr (aligned) return _mm_set_pd(y,x);
        else {
            auto v = _mm_mul_pd(_mm_set_pd(inverse[0].y,inverse[0].x),_mm_set1_pd(x));
            v = _mm_add_pd(v,_mm_mul_pd(_mm_set_pd(inverse[1].y,inverse[1].x),_mm_set1_pd(y)));
            return _mm_add_pd(v,_mm_mul_pd(_mm_set_pd(inverse[2].y,inverse[2].x),_mm_set1_pd(z)));
        }
    }
    double depth(double x, double y, double z) const noexcept {
        if constexpr (aligned) return z;
        else return inverse[0].z*x + inverse[1].z*y + inverse[2].z*z;
    }
public:
    explicit VisualProjection(const glm::mat4& frame) noexcept
        : inverse(aligned ? glm::dmat3(1) : glm::inverse(glm::dmat3(frame))), origin(frame[3]) {}
    void include(const glm::mat4& world, const Bounds& box) noexcept {
        const double x = world[3].x-origin.x, y = world[3].y-origin.y, z = world[3].z-origin.z;
        auto a = xy(x,y,z), b = a;
        double c = depth(x,y,z), d = c;
        const auto add = [&](int i) {
            const auto& v = world[i];
            const auto axis = xy(v.x,v.y,v.z);
            const auto dz = depth(v.x,v.y,v.z);
            const double l = box.lower[i], h = box.upper[i];
            const auto lo = _mm_mul_pd(axis,_mm_set1_pd(l)), hi = _mm_mul_pd(axis,_mm_set1_pd(h));
            a = _mm_add_pd(a,_mm_min_pd(lo,hi));
            b = _mm_add_pd(b,_mm_max_pd(lo,hi));
            c += std::min(dz*l,dz*h);
            d += std::max(dz*l,dz*h);
        };
        add(0);
        add(1);
        add(2);
        minXY = _mm_min_pd(minXY,a);
        maxXY = _mm_max_pd(maxXY,b);
        minZ = std::min(minZ,c);
        maxZ = std::max(maxZ,d);
    }
    glm::dvec3 minimum() const noexcept { return {_mm_cvtsd_f64(minXY),_mm_cvtsd_f64(_mm_unpackhi_pd(minXY,minXY)),minZ}; }
    glm::dvec3 maximum() const noexcept { return {_mm_cvtsd_f64(maxXY),_mm_cvtsd_f64(_mm_unpackhi_pd(maxXY,maxXY)),maxZ}; }
};
#else
template<bool aligned> using VisualProjection = PlainProjection<aligned>;
#endif

struct ProjectionRange {
    glm::dvec3 lower{0}, upper{0};
};

inline bool narrow(const ProjectionRange& projection,Bounds& box) noexcept {
    const auto& [lower,upper] = projection;
    // Round toward the outside when narrowing to the scene's float API.
    for (int i = 0; i < 3; ++i) {
        constexpr float limit = std::numeric_limits<float>::max();
        if (!(std::abs(lower[i]) <= limit && std::abs(upper[i]) <= limit))
            return false;
        auto a = float(lower[i]), b = float(upper[i]);
        box.lower[i] = a > lower[i] ? std::nextafter(a,-limit) : a;
        box.upper[i] = b < upper[i] ? std::nextafter(b,limit) : b;
    }
    return true;
}

// A walker chooses which mesh instances to evaluate. In all cases the
// answer comes from the same resolver, projection and outward rounding.
// A mesh placement is separate from the editable object. Evaluate
// the same matrix for the initial survey, the block index and refits.
template<class Lookup>
glm::mat4 visualWorld(const glm::mat4& world,const Mesh& mesh,Lookup& lookup) {
    const auto* placement=mesh.attributes.pose();
    if (!placement) return world;
    if (!placement->followNode) return world*placement->local;
    if constexpr (requires { lookup.nodeTransform(mesh.asset); })
        return world*placement->transform(lookup.nodeTransform(mesh.asset));
    throw std::invalid_argument("Animated instance bounds need a pose resolver");
}

template<class Lookup, class Walker>
VisualBounds readVisuals(const Session& scene, Entity entity, const glm::mat4& frame,
                         Lookup& lookup, Walker&& walk, ProjectionRange* precise=nullptr) {
    const auto& graph = scene.world();
    if (!graph.contains(entity)) throw std::invalid_argument("Invalid bounds target");
    if (const char* problem = BodyComponent::rootIssue({1,0,frame})) throw std::invalid_argument(problem);
    const auto& objects = scene.document().objects;
    const auto visibility = scene.visibilityFlags();
    const auto poses = graph.matrices();

    VisualBounds result;
    glm::dvec3 lower(0), upper(0);
    // A cold lookup can visit hundreds of thousands of instances. Keep a
    // small direct map on the stack and initialize only its validity bits,
    // so the common single-object query has constant setup cost.
    struct Record { AssetId id; const Bounds* bounds; };
    std::array<Record,128> cache;
    std::array<uint64_t,2> occupied{};
    static_assert(cache.size()==occupied.size()*64);
    const auto resolve = [&](AssetId id) -> const Bounds& {
        const auto index = size_t(id % cache.size());
        auto& word = occupied[index/64];
        const auto bit = uint64_t(1) << (index%64);
        auto& entry = cache[index];
        if ((word & bit) && id == entry.id) return *entry.bounds;
        const auto* box = lookup(id);
        if (!box) throw std::invalid_argument("Missing bounds for mesh " + std::to_string(id));
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(box->lower[i]) || !std::isfinite(box->upper[i]) || box->lower[i] > box->upper[i])
                throw std::invalid_argument("Invalid local mesh bounds");
        entry = {id,box};
        word |= bit;
        return *box;
    };

    const auto traverse = [&]<bool aligned>() {
        VisualProjection<aligned> projection(frame);
        auto visit = [&](uint32_t slot) -> const Bounds* {
            ++result.objects;
            const auto& mesh = objects[slot].mesh;
            if (!mesh || (!visibility.empty() && visibility[slot])) return nullptr;
            const auto& box = resolve(mesh->asset);
            if (mesh->attributes.pose()) projection.include(visualWorld(poses[slot],*mesh,lookup),box);
            else projection.include(poses[slot],box);
            ++result.meshes;
            return &box;
        };
        walk(visit,projection,result);
        if (result.meshes) {
            lower = projection.minimum();
            upper = projection.maximum();
        }
    };
    if (glm::mat3(frame)==glm::mat3(1)) traverse.template operator()<true>();
    else traverse.template operator()<false>();

    if (!narrow({lower,upper},result.box))
        throw std::invalid_argument("Transformed mesh bounds exceed scene precision");
    if (precise) *precise={lower,upper};
    return result;
}

} // namespace detail

// Read the current world, including live physics and script poses.
// The resolver returns a borrowed pointer to an indexed mesh's own
// bounds. Never silently omit a mesh with an unknown extent.
template<class Lookup>
VisualBounds measureVisuals(const Session& scene, Entity entity, bool descendants,
                            const glm::mat4& frame, Lookup&& lookup) {
    return detail::readVisuals(scene,entity,frame,lookup,[&](auto& visit,auto&,VisualBounds&) {
        if (descendants) scene.world().visitSubtree(entity,visit);
        else visit(entity.slot);
    });
}

} // namespace cosmic::scene
