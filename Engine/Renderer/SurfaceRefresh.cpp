#include "SurfaceRefresh.hpp"
#include "InstanceTransform.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#include <stdexcept>

namespace cosmic::cards {
uint32_t surfaceCount(std::span<const SurfaceAtlas::Range> ranges, const Draw& draw,
                      std::span<const SceneMaterial> materials) {
    if (draw.alphaBlend || draw.emissive || !draw.castShadow || draw.primitiveIndex >= ranges.size()) return 0;
    const auto& r = ranges[draw.primitiveIndex];
    if (r.mesh.firstIndex != draw.mesh.firstIndex || r.mesh.indexCount != draw.mesh.indexCount) return 0;
    if (r.count > SurfaceAtlas::maxTexels) throw std::invalid_argument("Surface chart exceeds layer addressing");
    // A solid surface can be visible from either side without a coverage
    // test. Give those sides independent lighting, as well as cutouts and
    // transmitting sheets. Winding rejection alone needs only the front.
    bool paired = draw.masked || draw.thinSheet;
    if (!draw.thinSheet && draw.materialIndex < materials.size()) {
        const auto& m = materials[draw.materialIndex];
        paired = !m.frontOnly || m.alphaCutoff > 0 || m.animatedCutoff;
    }
    return r.count * (paired ? 2 : 1);
}

bool replayLights(const Lighting& lights) {
    return !lights.daylight.moving && !lights.points.empty() && lights.points.size() <= 30 &&
           std::ranges::all_of(lights.points,[](const PointLight& light) { return light.mesh.count && !light.moving; });
}

uint32_t Reservation::replayOffset(uint64_t budget, uint32_t maxRange) const {
    if (!linkOffset) return 0;
    const auto offset = uint64_t(linkOffset)+uint64_t(capacity)*maskBytes;
    const auto attributes = offset+uint64_t(capacity)*sizeof(uint32_t);
    if (attributes > maxRange || attributes + uint64_t(capacity)*2*lightingBytes > budget) return 0;
    return uint32_t(offset);
}

Reservation reserve(std::span<const SurfaceAtlas::Range> ranges, std::span<const Draw> draws,
                    uint32_t current, uint64_t budget, uint32_t maxRange, bool links, bool stationary,
                    std::span<const SceneMaterial> materials) {
    uint64_t demand = 0;
    for (const auto& d : draws) demand += surfaceCount(ranges,d,materials);
    auto limit = [&](uint32_t stride) {
        return std::min<uint64_t>(maxRange/stride,budget/(stride+2*lightingBytes));
    };
    const auto dense = limit(surfaceBytes);
    if (!dense || current > dense) throw std::length_error("Surface cache budget or storage range too small");
    // Reserve room for edits. First maximize resident texels, then fit
    // the optional visibility mask and slack within both limits.
    const auto need = std::min(dense,std::max<uint64_t>(demand,1));
    const auto linked = limit(surfaceBytes+maskBytes);
    const bool enable = links && std::max<uint64_t>(need,current) <= linked;
    // A rigid scene can save irradiance and one sampling stream at
    // the boundary between fixed and mobile light sources. Never lose
    // a resident receiver or a deformation link to make room for this.
    const auto fixed = limit(surfaceBytes+stationaryBytes);
    const bool keep = stationary && !links && std::max<uint64_t>(need,current) <= fixed;
    // A still scene pays only for its initial receivers, rounded to 64 KiB
    // of records. After the first growth leave space for repeated edits.
    const auto target = current ? need+std::max<uint64_t>(need/8,4096) : (need+1023)/1024*1024;
    const auto capacity = current >= need ? current : std::min(enable ? linked : keep ? fixed : dense,target);
    const auto tail = uint32_t(capacity*surfaceBytes);
    // Mixed scenes cannot trade a visibility mask, a resident chart or
    // even capacity slack for the checkpoint. Place it after the masks.
    const bool paired = enable && stationary && capacity <= limit(surfaceBytes+maskBytes+stationaryBytes);
    return {demand,uint32_t(capacity),enable ? tail : 0u,
            paired ? uint32_t(tail+maskBytes*capacity) : keep ? tail : 0u};
}

namespace {
using glm::vec3;
using glm::vec4;
constexpr uint32_t samplesPerLeaf = groupSize/2;

Bounds unite(Bounds a, Bounds b) {
    return {glm::min(a.lower,b.lower),glm::max(a.upper,b.upper)};
}

float magnitude(Bounds b) {
    const auto v = glm::max(glm::abs(b.lower),glm::abs(b.upper));
    return std::max({v.x,v.y,v.z});
}

Bounds expand(Bounds b, float d) {
    return {b.lower-d,b.upper+d};
}

Bounds transform(const glm::mat4& world, Bounds local, float padding) {
    const auto center = vec3(world*vec4((local.lower+local.upper)*0.5f,1));
    const auto half = (local.upper-local.lower)*0.5f+padding;
    const auto extent = glm::abs(vec3(world[0]))*half.x+glm::abs(vec3(world[1]))*half.y+
                        glm::abs(vec3(world[2]))*half.z;
    // Include rayStart and room for barycentric and affine round-off.
    Bounds result{center-extent,center+extent};
    return expand(result,0.001f + 0.00001f*(magnitude(result)+glm::length(vec3(world[3]))));
}

bool outside(Bounds receiver, vec3 point, float reach) {
    const vec3 d = glm::clamp(point,receiver.lower,receiver.upper)-point;
    return glm::dot(d,d) > reach*reach;
}

// Limit the number of slab tests per light without dropping projection
// culling when a crowd crosses the limit. Split on the widest center axis
// so disjoint poses tend to stay separate. Only shadow bounds are merged.
// Motion history and bounce scheduling still see the exact endpoints.
void groupBlockers(std::span<Bounds> boxes, std::span<Bounds> groups) {
    if (boxes.size() == groups.size()) {
        std::ranges::copy(boxes,groups.begin());
        return;
    }
    if (groups.size() == 1) {
        auto box = boxes.front();
        for (const auto& other : boxes.subspan(1)) box = unite(box,other);
        groups.front() = box;
        return;
    }
    const auto center = [](Bounds b) { return b.lower*.5f + b.upper*.5f; };
    auto lo = center(boxes.front()), hi = lo;
    for (const auto& box : boxes.subspan(1)) {
        const auto p = center(box);
        lo = glm::min(lo,p);
        hi = glm::max(hi,p);
    }
    const auto size = hi-lo;
    int axis = size.y > size.x ? 1 : 0;
    if (size.z > size[axis]) axis = 2;
    const auto split = boxes.size()/2;
    std::ranges::nth_element(boxes,boxes.begin()+split,{},[&](Bounds b) { return center(b)[axis]; });
    const auto half = groups.size()/2;
    groupBlockers(boxes.first(split),groups.first(half));
    groupBlockers(boxes.subspan(split),groups.subspan(half));
}

} // namespace

LightVolume::LightVolume(const PointLight& source)
    : origin(source.position), range(source.range), radius(source.extent()), directional(source.directional) {
    if (source.spot.outer > 0) {
        axis = glm::normalize(source.spot.direction);
        sine = std::max(0.f,float(std::sin(source.spot.outer)));
        cosine = float(std::cos(source.spot.outer));
    }
}

bool LightVolume::affects(Bounds receiver) const {
    if (directional) return true;
    if (range!=0 && outside(receiver,origin,range)) return false;
    if (sine == 0) return true;
    const auto offset = .5f*(receiver.lower+receiver.upper)-origin;
    // Signed distance to the cone tangent in the meridional plane.
    // The box circumsphere and the source radius enlarge it in all
    // directions. Also exclude boxes fully behind the apex.
    const float extent = .5f*glm::length(receiver.upper-receiver.lower)+radius+.0001f*(1+range);
    const float axial = glm::dot(offset,axis);
    if (cosine >= 0 && axial < -extent) return false;
    const float bound = extent+axial*sine;
    const auto radial = glm::cross(axis,offset);
    const auto projected = glm::dot(radial,radial)*cosine*cosine;
    // The signed test is |radial| cos(theta) <= bound. Above 90 degrees
    // the unlit region is a cone pointing backward. Only reject a box
    // wholly inside it, including the finite radius of the source.
    if (cosine < 0) return bound >= 0 || projected >= bound*bound;
    return projected <= bound*bound;
}

// In one dimension a ray starts at some point in a receiver interval.
// Intersection with a blocker plane requires a + t*b >= 0. For the sun,
// b is the signed solar ray offset. For a finite source, substitute u=t/(1-t)
// in (1-t)*a + t*b >= 0. Then b depends only on source and blocker, so
// neither version needs divisions during traversal. A positive coefficient
// gives a lower bound, a negative coefficient an upper bound.
Beam::Beam(Bounds blocker, Bounds end, vec3 point, float reach, bool sun, uint32_t source)
    : lower(blocker.lower,0), upper(blocker.upper,0), inverseA(1), inverseB(1),
      center(point), range(reach), directional(sun), bit(source) {
    auto reciprocal = [](float x) {
        // Relax nearly parallel planes outwards. A source touching the
        // blocker must remain eligible, even if its only solution is t=1.
        return 1.f/(std::abs(x) < 1e-7f ? 1e-7f : x);
    };
    for (int i = 0; i < 3; ++i) {
        inverseA[i] = reciprocal(sun ? -end.lower[i] : upper[i]-end.lower[i]);
        inverseB[i] = reciprocal(sun ? end.upper[i] : end.upper[i]-lower[i]);
    }
}

std::array<glm::uvec4,4> Beam::planes() const {
    auto lo = lower;
    lo.w = directional ? 1.f : 1e30f;
    return {glm::floatBitsToUint(lo),glm::floatBitsToUint(upper),
            glm::floatBitsToUint(inverseA),glm::floatBitsToUint(inverseB)};
}

bool Beam::affects(Bounds r) const {
    if (!directional && range!=0 && outside(r,center,range)) return false;
    const float limit = directional ? 1.f : 1e30f;
#if defined(__SSE2__) || defined(_M_X64)
    // Clip all axes together. The fourth lane contributes [0,limit].
    const auto a = _mm_loadu_ps(&inverseA.x);
    const auto b = _mm_loadu_ps(&inverseB.x);
    const auto left = _mm_setr_ps(r.lower.x,r.lower.y,r.lower.z,0);
    const auto right = _mm_setr_ps(r.upper.x,r.upper.y,r.upper.z,0);
    const auto timeA = _mm_mul_ps(_mm_sub_ps(left,_mm_loadu_ps(&upper.x)),a);
    const auto timeB = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(&lower.x),right),b);
    const auto posA = _mm_cmpgt_ps(a,_mm_setzero_ps());
    const auto posB = _mm_cmpgt_ps(b,_mm_setzero_ps());
    const auto first = _mm_max_ps(_mm_and_ps(posA,timeA),_mm_and_ps(posB,timeB));
    const auto farT = _mm_set1_ps(limit);
    const auto lastA = _mm_or_ps(_mm_and_ps(posA,farT),_mm_andnot_ps(posA,timeA));
    const auto lastB = _mm_or_ps(_mm_and_ps(posB,farT),_mm_andnot_ps(posB,timeB));
    const auto last = _mm_min_ps(lastA,lastB);
    auto nearPairs = _mm_max_ps(first,_mm_movehl_ps(first,first));
    auto farPairs = _mm_min_ps(last,_mm_movehl_ps(last,last));
    const float entry = _mm_cvtss_f32(_mm_max_ss(nearPairs,_mm_shuffle_ps(nearPairs,nearPairs,1)));
    const float exit = _mm_cvtss_f32(_mm_min_ss(farPairs,_mm_shuffle_ps(farPairs,farPairs,1)));
#else
    float entry = 0, exit = limit;
    for (int i = 0; i < 3; ++i) {
        const auto a = (r.lower[i]-upper[i])*inverseA[i];
        const auto b = (lower[i]-r.upper[i])*inverseB[i];
        if (inverseA[i] > 0) entry = std::max(entry,a);
        else exit = std::min(exit,a);
        if (inverseB[i] > 0) entry = std::max(entry,b);
        else exit = std::min(exit,b);
    }
#endif
    return entry <= exit*(1.f + 1e-6f) + 1e-7f;
}

std::vector<Beam> influences(std::span<const Bounds> occluders, const Lighting& lighting) {
    std::vector<Beam> result;
    if (occluders.empty()) return result;
    // Match the visibility limit and the finite solar cone in cacheDirectLight.
    // The chord bounds the deviation of any endpoint from the central ray.
    if (lighting.sunLux > 0 || lighting.daylight.atmosphere.enabled) {
        const auto axis = glm::normalize(lighting.daylight.direction);
        const auto offset = axis*lighting.daylight.rayDistance;
        const float radius = 2*lighting.daylight.rayDistance*std::sin(lighting.daylight.angularRadius*0.5f)+0.002f;
        const auto end = expand({offset,offset},radius);
        for (auto box : occluders)
            result.push_back({expand(box,0.002f+0.00001f*magnitude(box)),end,{},0,true,31});
    }
    for (size_t i = 0; i < lighting.points.size(); ++i) {
        const auto& source = lighting.points[i];
        if (!glm::any(glm::greaterThan(source.intensity,vec3(0)))) continue;
        if (source.directional) {
            const auto offset=-glm::normalize(source.spot.direction)*lighting.daylight.rayDistance;
            const auto end=expand({offset,offset},.002f+.00001f*lighting.daylight.rayDistance);
            for (auto box:occluders)
                result.push_back({expand(box,.002f+.00001f*magnitude(box)),end,{},0,true,uint32_t(i%31)});
            continue;
        }
        // The spherical shadow ray stops before its closest approach to
        // the light. That closest point is inside the source sphere. For
        // a mesh the endpoints lie on emitting triangles. Its enclosing
        // sphere can extend well past the lamp on a thin axis.
        const auto c = source.position;
        auto end = expand({c,c},source.extent());
        if (source.mesh.count) {
            if (source.mesh.first > lighting.triangles.size() ||
                source.mesh.count > lighting.triangles.size()-source.mesh.first)
                throw std::invalid_argument("Invalid light mesh in surface refresh");
            const auto first = lighting.triangles[source.mesh.first].a;
            end = {first,first};
            for (const auto& t : lighting.triangles.subspan(source.mesh.first,source.mesh.count)) {
                end = unite(end,{t.a,t.a});
                end = unite(end,{t.a+t.u,t.a+t.u});
                end = unite(end,{t.a+t.v,t.a+t.v});
            }
        }
        const float margin = 0.003f+0.00001f*(magnitude(end)+source.range);
        const auto extent = glm::max(glm::abs(end.lower-c),glm::abs(end.upper-c));
        const auto reach = std::max(source.range,glm::length(extent))+margin;
        for (auto box : occluders) {
            box = expand(box,margin+0.00001f*magnitude(box));
            if (source.range==0 || !outside(box,c,reach))
                result.push_back({box,expand(end,margin),c,source.range==0 ? 0.f : source.range+margin,false,uint32_t(i%31)});
        }
    }
    return result;
}

Changes compare(std::span<const Pose> previous, std::span<const InstanceData> current, const Lighting& lighting,
                std::span<const MeshChange> shapes) {
    if (previous.size() != current.size()) return {};
    std::vector<Bounds> rigidBounds, shadowBounds;
    Changes changes;
    changes.moved.resize(current.size());
    changes.shapeOnly = !shapes.empty();
    for (size_t i = 0; i < current.size(); ++i) {
        const auto& now = current[i];
        if (!now.identity.w || !previous[i].affectsTransport) continue;
        if (!shapes.empty() && now.identity.z >= shapes.size()) return {};
        const auto shape = shapes.empty() ? MeshChange{} : shapes[now.identity.z];
        if (previous[i].hidden || !now.visible()) {
            if (previous[i].hidden && !now.visible()) continue;
            changes.shapeOnly=false;
            changes.moved[i]=1;
            // A hidden pose casts no shadow. Only the occupied endpoint
            // can affect other receivers. Never sweep a parked instance.
            if (now.visible()) rigidBounds.push_back({vec3(now.lower),vec3(now.upper)});
            else rigidBounds.push_back(previous[i].box);
            continue;
        }
        const bool deformed = previous[i].shape.revision != shape.revision;
        const bool rigid = previous[i].world != now.world;
        if (!deformed && !rigid) continue;
        const bool fixedMoved = rigid && !shape.fullyDeformable;
        if (fixedMoved) changes.shapeOnly = false;
        // Transform the previous world box by the difference of the two
        // poses. The largest displacement in an affine box occurs at a
        // corner. Bound the spatial trail to a fraction of a meter.
        const auto& box = previous[i].box;
        float travel = 0;
        if (rigid) {
            const glm::mat3 linear(previous[i].world);
            if (instance::needsProjection(linear,glm::determinant(linear))) {
                // A flattened or tiny pose has no reliable float inverse.
                // Opposing world corners still bound every point's travel.
                travel=glm::length(glm::max(glm::abs(vec3(now.upper)-box.lower),
                                            glm::abs(box.upper-vec3(now.lower))));
            } else {
                const auto delta = now.world * glm::inverse(previous[i].world);
                for (unsigned j = 0; j < 8; ++j) {
                    vec3 p{j&1 ? box.upper.x : box.lower.x,j&2 ? box.upper.y : box.lower.y,
                           j&4 ? box.upper.z : box.lower.z};
                    travel = std::max(travel,glm::length(vec3(delta*vec4(p,1))-p));
                }
            }
        }
        if (deformed) {
            // Sum object-space travel across all edits since submission.
            // The Frobenius norm also bounds a shear or nonuniform scale.
            double square = 0;
            for (int j = 0; j < 3; ++j) {
                const glm::dvec3 axis(now.world[j]);
                square += glm::dot(axis,axis);
            }
            travel += float(std::max(0.0,shape.travel-previous[i].shape.travel)*std::sqrt(square));
        }
        // A material-space change can sample a completely different
        // texel even when every vertex stays in place.
        changes.moved[i] = previous[i].shape.appearanceRevision!=shape.appearanceRevision ?
                           1 : uint8_t(std::clamp(0.35f/std::max(travel,0.001f),1.f,12.f));
        // A short sweep can test both poses with one slightly wider
        // blocker. Keep disjoint poses separate to avoid recapturing a
        // whole room when a caster teleports across it.
        const Bounds after{vec3(now.lower),vec3(now.upper)};
        // Keep the full motion envelope for transport cadence. For
        // visibility replay only the deformable sections can have moved
        // when both instance transforms are identical. Fall back on the
        // full box at either endpoint without a published section bound.
        const auto beforeShadow = !rigid && previous[i].shape.deformable ?
            transform(previous[i].world,*previous[i].shape.deformable,0) : box;
        const auto afterShadow = !rigid && shape.deformable ?
            transform(now.world,*shape.deformable,0) : after;
        auto& occluders = fixedMoved ? rigidBounds : changes.deformation;
        const auto full = unite(box,after);
        const auto sides = glm::max(box.upper-box.lower,after.upper-after.lower);
        if (glm::all(glm::lessThanEqual(full.upper-full.lower,1.3f*sides+0.001f))) {
            occluders.push_back(full);
            if (!fixedMoved) shadowBounds.push_back(unite(beforeShadow,afterShadow));
        } else {
            occluders.push_back(box);
            occluders.push_back(after);
            if (!fixedMoved) {
                shadowBounds.push_back(beforeShadow);
                shadowBounds.push_back(afterShadow);
            }
        }
    }
    // Bound the shadow search per light, not the number of moving
    // instances. Keep both endpoints for history even when a group
    // conservatively selects extra receivers. The CPU tree visits at
    // most 16 rigid regions per light, the GPU at most 32 posed ones.
    const auto project = [&](std::vector<Bounds>& boxes, std::span<Bounds> groups) {
        if (boxes.size() <= groups.size()) return influences(boxes,lighting);
        groupBlockers(boxes,groups);
        return influences(groups,lighting);
    };
    if (!rigidBounds.empty()) {
        std::array<Bounds,16> groups;
        changes.beams = project(rigidBounds,groups);
    }
    if (!shadowBounds.empty()) {
        changes.mixed = !rigidBounds.empty();
        // Keep both kinds of movement in the bounce and sun envelopes.
        changes.deformation.insert(changes.deformation.end(),rigidBounds.begin(),rigidBounds.end());
        std::array<Bounds,32> groups;
        changes.animated = project(shadowBounds,groups);
        const auto& beams = changes.animated;
        auto& table = changes.projections;
        table.resize(32,glm::uvec4(0));
        table.reserve(32+4*beams.size());
        for (uint32_t bit = 0; bit < 32; ++bit) {
            table[bit].x = uint32_t(table.size());
            for (const auto& beam : beams) {
                if (beam.sourceBit() != bit) continue;
                const auto planes = beam.planes();
                table.insert(table.end(),planes.begin(),planes.end());
                ++table[bit].y;
            }
        }
    }
    changes.local = true;
    return changes;
}

SunCells sunCells(std::span<const Bounds> deformation, const Daylight& sun) {
    // Each cell stores the nearest depth to the sun where a receiver
    // can still see a moving caster along some direction on the disk.
    SunCells table{};
    table.fill(glm::uvec4(glm::floatBitsToUint(-std::numeric_limits<float>::max())));
    if (deformation.empty()) return table;
    const auto axis = glm::normalize(sun.direction);
    const auto u = glm::normalize(glm::cross(axis,std::abs(axis.y) < .9f ? vec3(0,1,0) : vec3(1,0,0)));
    const auto v = glm::cross(axis,u);
    Bounds total = deformation.front();
    for (auto box : deformation) total = unite(total,box);
    // Bound the offset from the central direction at the farthest shadow
    // sample, including the origin offset and projection round-off.
    const float margin = .01f + .00005f*magnitude(total);
    const float slope = std::tan(sun.angularRadius);
    const float pad = sun.rayDistance*slope + margin;
    auto row = [&](vec3 normal) {
        const auto center = (total.lower+total.upper)*.5f;
        const float radius = glm::dot(glm::abs(normal),(total.upper-total.lower)*.5f) + pad + .01f;
        const auto scaled = normal*(32.f/radius);
        return vec4(scaled,32.f-glm::dot(scaled,center));
    };
    const vec4 x = row(u), y = row(v);
    table[0] = glm::floatBitsToUint(x);
    table[1] = glm::floatBitsToUint(y);
    const float dx = 1.f/glm::length(vec3(x)), dy = 1.f/glm::length(vec3(y));
    const auto index = [](float cell) { return uint32_t(std::clamp(cell,0.f,63.f)); };
    for (auto box : deformation) {
        const vec3 center = (box.lower+box.upper)*.5f;
        const vec3 half = (box.upper-box.lower)*.5f;
        const float cx = glm::dot(x,vec4(center,1)), cy = glm::dot(y,vec4(center,1));
        const float ex = glm::dot(glm::abs(u),half) + margin;
        const float ey = glm::dot(glm::abs(v),half) + margin;
        const float front = glm::dot(axis,center) + glm::dot(glm::abs(axis),half) + margin;
        const float rx = (ex+sun.rayDistance*slope)/dx, ry = (ey+sun.rayDistance*slope)/dy;
        // A ray can only span the transverse gap to the box if its
        // travel along the light axis is at least gap / tan(radius).
        // Include all positions in each cell and err toward more work.
        for (auto j = index(cy-ry); j <= index(cy+ry); ++j) {
            const float gapY = (std::abs(j+.5f-cy)-.5f)*dy-ey;
            for (auto i = index(cx-rx); i <= index(cx+rx); ++i) {
                const float gapX = (std::abs(i+.5f-cx)-.5f)*dx-ex;
                const float depth = front - std::max({0.f,gapX,gapY})/slope;
                auto& value = table[2+16*j+i/4][i&3];
                value = glm::floatBitsToUint(std::max(glm::uintBitsToFloat(value),depth));
            }
        }
    }
    return table;
}

MotionCells motionCells(std::span<const Bounds> deformation) {
    MotionCells table{};
    if (deformation.empty()) return table;
    // At 32 cells per axis one vertical column fits a single word.
    // Store both endpoint boxes of a long step, leaving the gap clear.
    constexpr float margin = 1.f;
    Bounds total = deformation.front();
    for (const auto& box : deformation) total = unite(total,box);
    total = expand(total,margin+0.001f);
    const auto scale = 32.f/glm::max(total.upper-total.lower,vec3(0.001f));
    table[0] = glm::uvec4(glm::floatBitsToUint(total.lower),0);
    table[1] = glm::uvec4(glm::floatBitsToUint(scale),0);
    auto cell = [&](vec3 p) {
        return glm::uvec3(glm::clamp((p-total.lower)*scale,vec3(0),vec3(31)));
    };
    for (const auto& box : deformation) {
        const auto start = cell(box.lower-margin);
        const auto end = cell(box.upper+margin);
        const auto bits = (UINT32_MAX << start.z) & (UINT32_MAX >> (31-end.z));
        for (auto y=start.y; y<=end.y; ++y)
            for (auto x=start.x; x<=end.x; ++x)
                table[2+8*y+x/4][x%4] |= bits;
    }
    return table;
}

uint64_t Coverage::requiredBytes(const SurfaceAtlas& atlas) {
    uint64_t total{};
    for (const auto& range : atlas.ranges) {
        if (range.count>SurfaceAtlas::maxTexels || range.samples>atlas.words.size() ||
            range.count>(atlas.words.size()-range.samples)/2)
            throw std::invalid_argument("Invalid primitive for card refresh");
        if (range.count) total+=2u*std::bit_ceil((range.count+samplesPerLeaf-1)/samplesPerLeaf);
        if (total>UINT32_MAX) throw std::length_error("Surface coverage index too large");
    }
    return total*sizeof(Bounds)+atlas.ranges.size()*sizeof(Tree);
}

void Coverage::build(const SurfaceAtlas& atlas, std::span<const Vertex> vertices, std::span<const uint32_t> indices,
                     std::stop_token cancel) {
    if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
    nodes.clear();
    trees.clear();
    trees.reserve(atlas.ranges.size());
    nodes.reserve((requiredBytes(atlas)-atlas.ranges.size()*sizeof(Tree))/sizeof(Bounds));
    for (const auto& range : atlas.ranges) {
        if (range.samples > atlas.words.size() || range.count > (atlas.words.size()-range.samples)/2 ||
            range.mesh.firstIndex > indices.size() || range.mesh.indexCount > indices.size()-range.mesh.firstIndex ||
            !(std::isfinite(range.density) && range.density > 0) || range.count > SurfaceAtlas::maxTexels)
            throw std::invalid_argument("Invalid primitive for card refresh");
        const auto count = (range.count+samplesPerLeaf-1)/samplesPerLeaf;
        const auto leaves = std::bit_ceil(count);
        if (nodes.size() > UINT32_MAX-2*leaves) throw std::length_error("Surface coverage index too large");
        const auto first = uint32_t(nodes.size());
        // A mask refinement stays within the triangle's dominant-axis
        // projected cell. The greatest possible 3D shift is sqrt(6) texels.
        trees.push_back({first,leaves,count,2.5f/range.density});
        if (!count) continue;
        nodes.resize(size_t(first)+2*leaves);
        auto node = nodes.data()+first;
        const auto stream = indices.subspan(range.mesh.firstIndex,range.mesh.indexCount);
        for (uint32_t j = 0; j < range.count; ++j) {
            if (!(j&4095) && cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
            const size_t pair = size_t(range.samples)+2*j;
            const auto t = atlas.words[pair];
            if (t >= stream.size()/3) throw std::invalid_argument("Invalid surface triangle");
            auto point = [&](uint32_t k) {
                uint32_t index = stream[3*t+k];
                if (index >= vertices.size()) throw std::invalid_argument("Invalid surface vertex");
                return vertices[index].position;
            };
            const uint32_t code = atlas.words[pair+1];
            float u = float(code & 65535u)/65535.f;
            float v = std::min(float(code >> 16)/65535.f,1.f-u);
            auto p = (1.f-u-v)*point(0)+u*point(1)+v*point(2);
            auto& box = node[leaves+j/samplesPerLeaf];
            if (!(j%samplesPerLeaf)) box = {p,p};
            else box = unite(box,{p,p});
        }
        // Padding the last node avoids sentinels in the reduction.
        for (auto j = count; j < leaves; ++j) node[leaves+j] = node[leaves+count-1];
        for (auto j = leaves-1; j > 0; --j) node[j] = unite(node[2*j],node[2*j+1]);
    }
}

void Coverage::select(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                      bool paired, bool masked, std::span<const Beam> beams, Scratch* scratch, bool refineOnGpu) const {
    visitRegions(result,primitive,world,paired,masked,beams,scratch,refineOnGpu);
}

void Coverage::selectLights(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                            bool paired, bool masked, std::span<const LightVolume> lights, Scratch* scratch) const {
    visitRegions(result,primitive,world,paired,masked,lights,scratch);
}

template<class Region>
void Coverage::visitRegions(std::vector<uint32_t>& result, uint32_t primitive, const glm::mat4& world,
                           bool paired, bool masked, std::span<const Region> regions, Scratch* scratch, bool refineOnGpu) const {
    result.clear();
    const auto& tree = trees.at(primitive);
    if (!tree.count || regions.empty()) return;
    const auto perTask = paired ? 1u : 2u;
    const auto padding = masked ? tree.padding : 0.f;
    const auto root = transform(world,nodes[tree.first+1],padding);
    if (tree.leaves <= perTask) {
        for (const auto& region : regions)
            if (region.affects(root)) {
                result.push_back(0);
                break;
            }
        return;
    }
    Scratch local;
    auto& candidates = (scratch ? *scratch : local).candidates;
    candidates.clear();
    for (size_t j = 0; j < regions.size(); ++j)
        if (regions[j].affects(root)) candidates.push_back(j);
    if (candidates.empty()) return;
    // A second test at the exact receiver position can cheaply reject
    // extra tasks. Bound CPU work by stopping four levels higher.
    const auto span = refineOnGpu ? 16u*perTask : perTask;
    // A subgroup inherits only the regions that reached its parent. In-place
    // partitioning leaves the parent's complete set available to its sibling.
    auto visit = [&](auto& recurse, uint32_t node, uint32_t start, uint32_t length, size_t count) -> void {
        if (start >= tree.count) return;
        const auto receiver = transform(world,nodes[tree.first+node],padding);
        if (length <= span) {
            for (size_t j = 0; j < count; ++j) {
                if (regions[candidates[j]].affects(receiver)) {
                    const auto end = std::min(start+length,tree.count);
                    for (auto k=start;k<end;k+=perTask) result.push_back(k/perTask);
                    break;
                }
            }
            return;
        }
        auto end = std::partition(candidates.begin(),candidates.begin()+count,
                                  [&](size_t i){ return regions[i].affects(receiver); });
        const auto active = size_t(end-candidates.begin());
        if (!active) return;
        recurse(recurse,2*node,start,length/2,active);
        recurse(recurse,2*node+1,start+length/2,length/2,active);
    };
    const auto half = tree.leaves/2;
    visit(visit,2,0,half,candidates.size());
    visit(visit,3,half,half,candidates.size());
}
} // namespace cosmic::cards
