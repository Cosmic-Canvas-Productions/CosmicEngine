#include "Skinning.hpp"
#include <Animation/DualQuaternion.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace cosmic {
namespace {
using glm::vec3;
using glm::vec4;

bool finite(vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

vec3 project(const SkinTransform& m, vec4 v) {
    return {glm::dot(m.x,v),glm::dot(m.y,v),glm::dot(m.z,v)};
}

vec3 radius(const SkinTransform& m, vec3 e) {
    return {glm::dot(glm::abs(vec3(m.x)),e),glm::dot(glm::abs(vec3(m.y)),e),glm::dot(glm::abs(vec3(m.z)),e)};
}

void validate(const SkinTransform& m) {
    const auto x = vec3(m.x), y = vec3(m.y), z = vec3(m.z);
    if (!finite(x) || !finite(y) || !finite(z) || !finite({m.x.w,m.y.w,m.z.w}))
        throw std::invalid_argument("Invalid joint transform");
}

float largestComponent(vec3 v) {
    return std::max({std::abs(v.x),std::abs(v.y),std::abs(v.z)});
}

// Divide out the positive scale of each source axis. This preserves
// handedness when a valid triple product is outside the float range.
vec3 frameScale(vec3 a,vec3 b,vec3 c) {
    const auto s=glm::max(glm::abs(a),glm::max(glm::abs(b),glm::abs(c)));
    return glm::max(s,vec3(std::numeric_limits<float>::min()));
}

bool reflectedFrame(vec3 a,vec3 b,vec3 c) {
    const float d=glm::dot(a,glm::cross(b,c));
    if (std::isfinite(d) && std::abs(d)>=std::numeric_limits<float>::min()) return d<0;
    const auto s=frameScale(a,b,c);
    return glm::dot(a/s,glm::cross(b/s,c/s))<0;
}

vec3 areaDirection(vec3 a,vec3 b,vec3 c,vec3 n) {
    const auto dx=glm::cross(b,c);
    const auto v=vec3(glm::dot(dx,n),glm::dot(glm::cross(c,a),n),glm::dot(glm::cross(a,b),n));
    return reflectedFrame(a,b,c) ? -v : v;
}

vec4 tangentFrame(vec3 direction,vec3 normal,float handedness) {
    const auto normalLength=glm::dot(normal,normal);
    const auto scale=largestComponent(direction);
    if (!(normalLength>1.e-20f) || !(scale>0 && std::isfinite(scale))) return {};
    direction/=scale;
    direction-=normal*(glm::dot(normal,direction)/normalLength);
    const auto length=glm::dot(direction,direction);
    if (!(length>1.e-20f && std::isfinite(length))) return {};
    return {direction/std::sqrt(length),handedness};
}

Bounds emptyBounds() {
    constexpr float maxValue = std::numeric_limits<float>::max();
    return {vec3(maxValue),vec3(-maxValue)};
}
} // namespace

SkinTransform::SkinTransform(const glm::mat4& affine) {
    const auto t = glm::transpose(affine);
    if (t[3] != vec4(0,0,0,1)) throw std::invalid_argument("Expected an affine skin matrix");
    x = t[0];
    y = t[1];
    z = t[2];
    validate(*this);
}

vec3 SkinTransform::point(vec3 p) const {
    return project(*this,vec4(p,1));
}

vec3 SkinTransform::normal(vec3 n) const {
    // The cofactor matrix also maps surface normals when an authored
    // joint or blend collapses one axis. If no area survives, keep a
    // finite normal for the next update and for CPU/GPU parity.
    const auto a = vec3(x), b = vec3(y), c = vec3(z);
    auto value=areaDirection(a,b,c,n);
    const auto length=glm::dot(value,value);
    if (length>1e-20f && std::isfinite(length)) return value/std::sqrt(length);

    // With A=B*diag(scale), inverse-transpose(A) n is
    // inverse-transpose(B) (n/scale). Avoid subnormal cofactors.
    auto magnitude=largestComponent(value);
    if (!(magnitude>=std::numeric_limits<float>::min() && finite(value))) {
        const auto scale=frameScale(a,b,c);
        const auto scaled=n/scale;
        const auto weight=largestComponent(scaled);
        value=areaDirection(a/scale,b/scale,c/scale,weight>0 ? scaled/weight : n);
        magnitude=largestComponent(value);
        if (!(magnitude>0)) {
            value=project(*this,vec4(n,0));
            magnitude=largestComponent(value);
        }
    }
    return magnitude>0 && finite(value) ? glm::normalize(value/magnitude) : glm::normalize(n);
}

vec4 SkinTransform::tangent(vec4 authored,vec3 posedNormal) const {
    if (authored.w==0 || *this==SkinTransform{}) return authored;
    const auto sign=reflectedFrame(vec3(x),vec3(y),vec3(z)) ? -authored.w : authored.w;
    return tangentFrame(project(*this,vec4(vec3(authored),0)),posedNormal,sign);
}

void deformTangents(std::span<const Vertex> rest,std::span<const Vertex> posed,
                    std::span<const uint32_t> indices,uint32_t firstVertex,
                    std::span<const vec4> authored,std::span<vec4> result) {
    if (posed.size()!=rest.size() || authored.size()!=rest.size() || result.size()!=rest.size() || indices.size()%3)
        throw std::invalid_argument("Invalid tangent deformation streams");
    if (std::equal(rest.begin(),rest.end(),posed.begin(),[](const auto& a,const auto& b) {
            return a.position==b.position && a.normal==b.normal;
        })) {
        std::ranges::copy(authored,result.begin());
        return;
    }
    std::ranges::fill(result,vec4(0));
    for (size_t face=0;face<indices.size();face+=3) {
        const auto a=indices[face]-firstVertex,b=indices[face+1]-firstVertex,c=indices[face+2]-firstVertex;
        if (std::max({a,b,c})>=rest.size()) throw std::invalid_argument("Invalid tangent triangle");
        const auto u=rest[b].position-rest[a].position,v=rest[c].position-rest[a].position;
        const auto du=posed[b].position-posed[a].position,dv=posed[c].position-posed[a].position;
        const auto area=glm::cross(u,v),moved=glm::cross(du,dv);
        for (auto index:{a,b,c}) {
            if (authored[index].w==0) continue;
            const auto normal=rest[index].normal;
            const auto determinant=glm::dot(normal,area);
            if (!determinant) continue;
            // Solve the original tangent in the projected edge basis.
            // Retaining the absolute determinant weights each contribution
            // by the original projected area and avoids division at slivers.
            const auto sign=determinant<0 ? -1.f : 1.f;
            const auto t=vec3(authored[index]);
            const auto mapped=du*glm::dot(t,glm::cross(v,normal))+dv*glm::dot(t,glm::cross(normal,u));
            result[index]+=sign*vec4(mapped,glm::dot(posed[index].normal,moved));
        }
    }
    for (size_t i=0;i<result.size();++i) {
        if (authored[i].w==0) continue;
        const auto sign=result[i].w<0 ? -authored[i].w : authored[i].w;
        result[i]=tangentFrame(vec3(result[i]),posed[i].normal,sign);
    }
}

SkinWeights SkinWeights::rigid(uint32_t joint) {
    if (joint > 65535) throw std::out_of_range("Joint index exceeds 16 bits");
    SkinWeights result;
    result.indices[0] = joint;
    return result;
}

SkinWeights SkinWeights::blend(glm::uvec4 joints, vec4 weights) {
    double sum = 0;
    for (int i = 0; i < 4; ++i) {
        if (joints[i] > 65535 || !std::isfinite(weights[i]) || weights[i]<0)
            throw std::invalid_argument("Invalid skin influence");
        sum += weights[i];
    }
    if (!(sum>0)) throw std::invalid_argument("Empty skin weights");
    // Round cumulative weights. This avoids independent rounding drift and
    // makes rigid assignments exact. Keep nonzero influences contiguous.
    SkinWeights result;
    result.values[0] = 0;
    double cumulative = 0;
    uint32_t previous = 0, slot = 0;
    for (int i = 0; i < 4; ++i) {
        cumulative += weights[i];
        const auto next = uint32_t(std::round(65535.0*cumulative/sum));
        if (next == previous) continue;
        const auto shift = (slot&1)*16;
        result.indices[slot/2] |= joints[i]<<shift;
        result.values[slot/2] |= (next-previous)<<shift;
        ++slot;
        previous = next;
    }
    return result;
}

SkinWeights SkinWeights::extended(uint32_t first,uint32_t count,float fraction) {
    if (!(fraction>=0 && fraction<=1) || !count || (!fraction && count<=4) ||
        count>65536 || first>UINT32_MAX-count) throw std::invalid_argument("Invalid skin weight range");
    SkinWeights result;
    result.indices[0]=first;
    result.indices[1]=count;
    result.values[0]=fraction ? UINT32_MAX : 0;
    result.values[1]=fraction ? std::bit_cast<uint32_t>(fraction) : 0;
    return result;
}

namespace {
glm::mat4 affine(const SkinTransform& m) {
    return glm::transpose(glm::mat4(m.x,m.y,m.z,glm::vec4(0,0,0,1)));
}
// Keep the section update allocation-free. The cache is local to one
// palette, so simultaneous actors and successive poses cannot alias.
// Colliding slots simply recompute the decomposition for that joint.
class JointCache {
    struct Entry {
        uint32_t index=UINT32_MAX;
        std::optional<animation::DualJoint> data;
    };
    std::array<Entry,64> entries;
    std::span<const glm::dmat3> bases;
public:
    explicit JointCache(std::span<const glm::dmat3> basis) : bases(basis) {}
    const animation::DualJoint& get(uint32_t index,const glm::mat4& m) {
        auto& e=entries[index%entries.size()];
        if (e.index!=index) {
            if (bases.empty()) e.data.emplace(m);
            else e.data.emplace(m,bases[index]);
            e.index=index;
        }
        return *e.data;
    }
};
SkinTransform evaluateDual(std::span<const SkinTransform> palette,std::span<const SkinElement> row,
                           float fraction,JointCache* cache,std::span<const glm::dmat3> bases={}) {
    animation::DualBlend blend(fraction);
    for (auto [joint,w]:row) {
        if (joint>=palette.size()) throw std::out_of_range("Skin joint out of range");
        const auto matrix=affine(palette[joint]);
        if (cache) blend.add(matrix,cache->get(joint,matrix),w);
        else if (!bases.empty()) blend.add(matrix,animation::DualJoint(matrix,bases[joint]),w);
        else blend.add(matrix,w);
    }
    return SkinTransform(blend.matrix());
}

// A dual-quaternion rotation can take a point beyond every individual
// joint image. Group the affected points by hemisphere anchor. Measure
// each distinct anchor/joint pair once, independent of vertex count.
double dualEnvelope(const SkinSection::DualSupport& group,std::span<const SkinTransform> previous,
                    std::span<const SkinTransform> next,JointCache& before,JointCache& after,Bounds& bounds) {
    using glm::dquat;
    using glm::dvec3;
    const auto length=[](dquat q){return std::sqrt(glm::dot(q,q));};
    const auto translation=[](const SkinTransform& m){return dvec3(m.x.w,m.y.w,m.z.w);};
    const auto c0=translation(previous[group.anchor]),c1=translation(next[group.anchor]);
    const dquat a0=before.get(group.anchor,affine(previous[group.anchor])).real;
    const dquat a1=after.get(group.anchor,affine(next[group.anchor])).real;
    const double n0=length(a0),n1=length(a1);
    const double sign=animation::rotationDot(a0,a1)<0 ? -1. : 1.;
    double projection0=n0,projection1=n1,translation0{},translation1{},dRotation{},dTranslation{};
    dvec3 scale{},dScale{};
    for (const auto joint:group.joints) {
        const auto& old=before.get(joint,affine(previous[joint]));
        const auto& current=after.get(joint,affine(next[joint]));
        const auto dot0=animation::rotationDot(a0,old.real),dot1=animation::rotationDot(a1,current.real);
        projection0=std::min(projection0,std::abs(dot0)/n0);
        projection1=std::min(projection1,std::abs(dot1)/n1);
        const auto q0=dot0<0 ? -old.real : old.real;
        const auto q1=(dot1<0 ? -current.real : current.real)*sign;
        // Rebase at the anchor so a large world translation neither
        // inflates the radius nor dominates a small displacement.
        const auto t0=dquat(0.,translation(previous[joint])-c0)*q0;
        const auto t1=dquat(0.,translation(next[joint])-c1)*q1;
        translation0=std::max(translation0,length(t0));
        translation1=std::max(translation1,length(t1));
        dRotation=std::max(dRotation,length(q1-q0));
        dTranslation=std::max(dTranslation,length(t1-t0));
        scale=glm::max(scale,glm::abs(current.scale));
        dScale=glm::max(dScale,glm::abs(current.scale-old.scale));
    }

    // The aligned quaternions all project non-negatively onto their
    // anchor. This bounds the length of their weighted sum from below.
    // The anchor contributes zero to the rebased translation numerator.
    const double other=1.-group.minimum;
    const double low0=group.minimum*n0+other*projection0;
    const double low1=group.minimum*n1+other*projection1;
    const double r=glm::length(scale*dvec3(group.extent));
    const double reach=r+other*translation1/low1;
    const auto pad=2.e-6*glm::max(glm::abs(c1)+reach,dvec3(1));
    const vec3 lo(c1-reach-pad),hi(c1+reach+pad);
    if (!finite(lo) || !finite(hi)) throw std::invalid_argument("Non-finite dual quaternion bounds");
    bounds.lower=glm::min(bounds.lower,lo);
    bounds.upper=glm::max(bounds.upper,hi);

    // Normalizing a quaternion changes distance by at most 1/minLength.
    // For the translation term use |inv(q)-inv(p)| = |q-p|/(|q||p|).
    const double turn=std::min(2.,2.*dRotation/std::min(low0,low1));
    const double move=glm::length(c1-c0)+other*(dTranslation+translation0*dRotation/low0)/low1+
                      glm::length(dScale*dvec3(group.extent))+r*turn;
    const double travel=move+.1*(glm::length(dScale)+turn*glm::length(scale));
    if (!std::isfinite(travel)) throw std::invalid_argument("Excessive dual quaternion displacement");
    return travel;
}
} // namespace

SkinTransform SkinWeights::evaluate(std::span<const SkinTransform> palette,std::span<const SkinElement> elements,
                                    std::span<const glm::dmat3> bases) const {
    if (!extended()) return evaluate(palette);
    if (firstElement()>elements.size() || elementCount()>elements.size()-firstElement() || !elementCount())
        throw std::out_of_range("Missing skin weights");
    const auto row=elements.subspan(firstElement(),elementCount());
    if (const auto fraction=dualWeight()) {
        if (!bases.empty() && bases.size()!=palette.size()) throw std::invalid_argument("Wrong joint basis count");
        return evaluateDual(palette,row,fraction,nullptr,bases);
    }
    if (row[0].joint>=palette.size()) throw std::out_of_range("Skin joint out of range");
    const auto& base=palette[row[0].joint];
    auto result=base;
    for (auto [joint,w]:row.subspan(1)) {
        if (joint>=palette.size()) throw std::out_of_range("Skin joint out of range");
        const auto& other=palette[joint];
        result.x+=w*(other.x-base.x);
        result.y+=w*(other.y-base.y);
        result.z+=w*(other.z-base.z);
    }
    return result;
}

SkinTransform SkinWeights::evaluate(std::span<const SkinTransform> palette) const {
    if (extended()) throw std::invalid_argument("Missing extended skin stream");
    if (joint(0) >= palette.size()) throw std::out_of_range("Skin joint out of range");
    const auto& base = palette[joint(0)];
    auto result = base;
    for (unsigned i = 1; i < 4 && weight(i); ++i) {
        if (joint(i) >= palette.size()) throw std::out_of_range("Skin joint out of range");
        const auto& other = palette[joint(i)];
        float w = float(weight(i))*(1.f/65535.f);
        result.x += w*(other.x-base.x);
        result.y += w*(other.y-base.y);
        result.z += w*(other.z-base.z);
    }
    return result;
}

void SkinSection::build(std::span<const Vertex> rest, const SkinBinding& input, uint32_t first, uint32_t weights) {
    if (rest.empty() || !input.jointCount || input.jointCount > 65536 || rest.size() != input.weights.size() ||
        input.jointCount > UINT32_MAX-first || rest.size() > UINT32_MAX-weights)
        throw std::invalid_argument("Invalid skin stream size");
    std::vector<Bounds> bounds(input.jointCount,emptyBounds());
    std::vector<uint32_t> seen(input.elements.empty() ? 0 : input.jointCount);
    std::vector<uint32_t> anchors;
    dual.clear();
    size_t cursor{};
    for (size_t i = 0; i < rest.size(); ++i) {
        const auto& w = input.weights[i];
        const auto p = rest[i].position;
        const float length2 = glm::dot(rest[i].normal,rest[i].normal);
        if (!finite(p) || !(length2 > 1e-12f) || !std::isfinite(length2))
            throw std::invalid_argument("Invalid bind position or normal");
        auto include=[&](uint32_t joint) {
            if (joint>=input.jointCount) throw std::invalid_argument("Skin references absent joint");
            // The upload remap uses this same list of active joints,
            // including joints touched only by dual quaternion rows.
            auto& box=bounds[joint];
            box.lower=glm::min(box.lower,p);
            box.upper=glm::max(box.upper,p);
        };
        if (w.extended()) {
            const auto fraction=w.dualWeight();
            if ((w.dualTagged() && !(fraction>0 && fraction<=1)) || !w.elementCount() ||
                w.firstElement()!=cursor || (!fraction && w.elementCount()<=4) ||
                w.elementCount()>input.jointCount || w.elementCount()>input.elements.size()-cursor)
                throw std::invalid_argument("Invalid skin weight range");
            double sum{};
            for (auto [joint,weight]:input.elements.subspan(cursor,w.elementCount())) {
                include(joint);
                if (seen[joint]==i+1 || !(weight>0 && weight<=1))
                    throw std::invalid_argument("Invalid or repeated extended skin influence");
                seen[joint]=uint32_t(i+1);
                sum+=weight;
            }
            if (std::abs(sum-1)>4*std::numeric_limits<float>::epsilon())
                throw std::invalid_argument("Unnormalized extended skin weights");
            if (fraction) {
                if (anchors.empty()) anchors.resize(input.jointCount,UINT32_MAX);
                const auto row=input.elements.subspan(cursor,w.elementCount());
                const auto anchor=row.front().joint;
                auto& slot=anchors[anchor];
                if (slot==UINT32_MAX) {
                    slot=uint32_t(dual.size());
                    dual.emplace_back().anchor=anchor;
                }
                auto& support=dual[slot];
                support.minimum=std::min(support.minimum,row.front().weight/sum);
                support.extent=glm::max(support.extent,glm::abs(p));
                for (const auto& member:row) support.joints.push_back(member.joint);
            }
            cursor+=w.elementCount();
        } else for (unsigned j=0;j<4 && w.weight(j);++j) include(w.joint(j));
    }
    if (cursor!=input.elements.size()) throw std::invalid_argument("Unreferenced skin weights");
    for (auto& support:dual) {
        auto& joints=support.joints;
        std::ranges::sort(joints);
        joints.erase(std::unique(joints.begin(),joints.end()),joints.end());
        joints.shrink_to_fit();
    }
    elements.assign(input.elements.begin(),input.elements.end());
    supports.clear();
    for (uint32_t j = 0; j < input.jointCount; ++j) {
        const auto& b = bounds[j];
        if (b.lower.x > b.upper.x) continue;
        const vec3 center = 0.5f*b.lower+0.5f*b.upper, extent = 0.5f*b.upper-0.5f*b.lower;
        supports.push_back({j,center,extent});
    }
    firstJoint = first;
    jointCount = input.jointCount;
    firstWeight = weights;
}

SkinSection::Measure SkinSection::measure(std::span<const SkinTransform> previous,
                                          std::span<const SkinTransform> next,
                                          std::span<const glm::dmat3> from,std::span<const glm::dmat3> to) const {
    if (!jointCount || previous.size()!=jointCount || next.size()!=jointCount ||
        from.size()!=to.size() || (!to.empty() && to.size()!=jointCount))
        throw std::invalid_argument("Wrong skin palette size");
    for (const auto& m : next) validate(m);
    for (const auto& basis:to)
        for (int i=0;i<3;++i)
            if (!finite(vec3(basis[i]))) throw std::invalid_argument("Invalid joint basis");

    // Linear points follow the convex hull of their joint images. For
    // mixed skins, the union with each dual bound covers any fraction.
    Bounds result = emptyBounds();
    // Squared local travel can overflow or underflow a float even for
    // a one-metre displacement after placement. Keep its full range
    // until the transport pass applies the world transform.
    double distance2 = 0, turning2 = 0;
    const auto include=[&](const SkinTransform& m,const SkinTransform& old,const Support& s) {
        const auto p = m.point(s.center);
        const auto scale = radius(m,glm::abs(s.center)+s.extent)+glm::abs(vec3(m.x.w,m.y.w,m.z.w));
        const auto e = radius(m,s.extent)+2e-6f*glm::max(scale,vec3(1));
        if (!finite(p-e) || !finite(p+e))
            throw std::invalid_argument("Non-finite skin bounds");
        result.lower = glm::min(result.lower,p-e);
        result.upper = glm::max(result.upper,p+e);

        SkinTransform delta;
        delta.x = m.x-old.x;
        delta.y = m.y-old.y;
        delta.z = m.z-old.z;
        const glm::dvec3 d(glm::abs(delta.point(s.center))+radius(delta,s.extent));
        const glm::dvec3 x(delta.x), y(delta.y), z(delta.z);
        const double move = glm::dot(d,d), turn = glm::dot(x,x)+glm::dot(y,y)+glm::dot(z,z);
        if (!std::isfinite(move) || !std::isfinite(turn))
            throw std::invalid_argument("Excessive joint displacement");
        distance2 = std::max(distance2,move);
        turning2 = std::max(turning2,turn);
    };
    for (const auto& s:supports) include(next[s.joint],previous[s.joint],s);
    double travel=std::sqrt(distance2)+0.1*std::sqrt(turning2);
    if (!dual.empty()) {
        JointCache before(from),after(to);
        for (const auto& group:dual)
            travel=std::max(travel,dualEnvelope(group,previous,next,before,after,result));
    }
    return {result,travel};
}

void SkinSection::apply(std::span<const Vertex> rest, std::span<const SkinWeights> weights,
                        std::span<const SkinTransform> palette, std::span<Vertex> output,
                        std::span<const glm::dmat3> bases) const {
    if (palette.size()!=jointCount || weights.size()!=rest.size() || output.size()!=rest.size() ||
        (!bases.empty() && bases.size()!=jointCount))
        throw std::invalid_argument("Skin input size mismatch");
    std::optional<JointCache> cache;
    if (!dual.empty()) cache.emplace(bases);
    for (size_t i = 0; i < rest.size(); ++i) {
        const auto& row=weights[i];
        SkinTransform m;
        if (cache && row.dualTagged()) {
            if (row.firstElement()>elements.size() || row.elementCount()>elements.size()-row.firstElement() ||
                !row.elementCount()) throw std::out_of_range("Missing skin weights");
            m=evaluateDual(palette,std::span(elements).subspan(row.firstElement(),row.elementCount()),
                           row.dualWeight(),&*cache);
        } else m=row.evaluate(palette,elements);
        output[i] = rest[i];
        if (m == SkinTransform{}) continue;
        output[i].position = m.point(rest[i].position);
        output[i].normal = m.normal(rest[i].normal);
    }
}

} // namespace cosmic
