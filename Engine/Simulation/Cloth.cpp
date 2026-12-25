#include "Cloth.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <numbers>
#include <tuple>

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

namespace {
float dihedral(vec3 edge,vec3 left,vec3 right) {
    return std::atan2(glm::dot(edge,glm::cross(left,right))/glm::length(edge),glm::dot(left,right));
}
} // namespace

ClothPatch::ClothPatch(std::span<const vec3> source, std::span<const uint32_t> faces,
                       std::span<const uint8_t> pinned, SurfaceMaterial m) {
    if (source.size()<3 || source.size()>UINT32_MAX || faces.empty() || faces.size()%3 ||
        faces.size()>UINT32_MAX || pinned.size()!=source.size() ||
        !std::ranges::all_of(source,[](vec3 p) { return finite(p); }) ||
        std::ranges::any_of(pinned,[](uint8_t p) { return p>1; }))
        throw std::invalid_argument("Cloth needs finite vertices, triangle indices and one pin flag per vertex");
    for (float v0 : {m.massPerArea,m.stretch,m.bending,m.damping,m.pressure,m.skinFriction})
        if (!std::isfinite(v0) || v0<0.f) throw std::invalid_argument("Invalid cloth material");
    if (m.massPerArea<=0 || m.stretch<=0) throw std::invalid_argument("Cloth needs mass and tensile stiffness");
    decay=std::exp(-m.damping*step);
    pressure=.5f*1.225f*m.pressure;
    friction=.5f*1.225f*m.skinFriction;
    rest.assign(source.begin(),source.end());
    inverseMass.resize(rest.size());
    force.resize(rest.size());
    triangles.assign(faces.begin(),faces.end());
    reset();

    // Sort once to pair opposite vertices. Neither unordered iteration nor
    // the direction a face was wound affects constraint projection order.
    struct Side { uint32_t a,b,c; float area; };
    std::vector<Side> sides;
    sides.reserve(faces.size());
    for (size_t i=0;i<faces.size();i+=3) {
        const auto a=faces[i], b=faces[i+1], c=faces[i+2];
        if (std::max({a,b,c})>=rest.size()) throw std::invalid_argument("Invalid cloth vertex index");
        const auto area=.5f*glm::length(glm::cross(rest[b]-rest[a],rest[c]-rest[a]));
        if (!(area>1e-10f) || !std::isfinite(area)) throw std::invalid_argument("Degenerate cloth triangle");
        auto side=[&](uint32_t x0,uint32_t y,uint32_t z) {
            sides.push_back({std::min(x0,y),std::max(x0,y),z,area});
            inverseMass[x0]+=m.massPerArea*area/3.f;
        };
        side(a,b,c); side(b,c,a); side(c,a,b);
        mass+=area*m.massPerArea;
    }
    if (!std::isfinite(mass)) throw std::invalid_argument("Invalid cloth mass");
    for (size_t i=0;i<rest.size();++i) {
        if (!inverseMass[i] || !std::isfinite(1.f/inverseMass[i]))
            throw std::invalid_argument("Unused or massless cloth vertex");
        inverseMass[i]=pinned[i] ? 0.f : 1.f/inverseMass[i];
    }
    std::ranges::sort(sides,[](const Side& a,const Side& b) {
        return std::tie(a.a,a.b,a.c)<std::tie(b.a,b.b,b.c);
    });
    // Surface-area weighting keeps the membrane and hinge response stable
    // as triangle dimensions change. Use the actual rest fold, even at seams.
    for (size_t i=0;i<sides.size();) {
        const auto [a,b,c,area]=sides[i];
        size_t end=i+1;
        while (end<sides.size() && sides[end].a==a && sides[end].b==b) ++end;
        if (end-i>2 || (end-i==2 && sides[i+1].c==c))
            throw std::invalid_argument("Split non-manifold or repeated cloth triangles before simulation");
        const auto edge=rest[b]-rest[a];
        const float square=glm::dot(edge,edge);
        const float total=area+(end-i==2 ? sides[i+1].area : 0.f);
        if (!std::isfinite(square) || square<=0) throw std::invalid_argument("Invalid cloth edge");
        const float wa=inverseMass[a],wb=inverseMass[b];
        if (wa+wb>0) {
            const float denom=wa+wb+square/(m.stretch*total*step*step);
            stretch.push_back({a,b,std::sqrt(square),wa/denom,wb/denom});
        }
        if (end-i==2 && m.bending>0) {
            const auto d=sides[i+1].c;
            const auto left=glm::cross(edge,rest[c]-rest[a]),right=glm::cross(rest[d]-rest[a],edge);
            if (wa+wb+inverseMass[c]+inverseMass[d]>0)
                hinges.push_back({a,b,c,d,dihedral(edge,left,right),total/(3*m.bending*square*step*step)});
        }
        i=end;
    }
}

void ClothPatch::projectHinge(const Hinge& hinge) {
    const auto [a,b,c,d,angle,alpha]=hinge;
    const auto edge=x[b]-x[a],u=x[c]-x[a],w=x[d]-x[a];
    const auto left=glm::cross(edge,u),right=glm::cross(w,edge);
    const float l2=glm::dot(left,left), r2=glm::dot(right,right), e2=glm::dot(edge,edge);
    if (std::min({l2,r2,e2})<=1e-20f) return;
    const float length=std::sqrt(e2);
    const auto gc=left*(-length/l2), gd=right*(-length/r2);
    const auto gb=-(gc*glm::dot(u,edge)+gd*glm::dot(w,edge))/e2;
    const auto ga=-gb-gc-gd;
    const float sum=inverseMass[a]*glm::dot(ga,ga)+inverseMass[b]*glm::dot(gb,gb)+
                    inverseMass[c]*glm::dot(gc,gc)+inverseMass[d]*glm::dot(gd,gd);
    if (!(sum>0)) return;
    const float error=std::remainder(dihedral(edge,left,right)-angle,2.f*std::numbers::pi_v<float>);
    const float lambda=-error/(sum+alpha);
    x[a]+=ga*(lambda*inverseMass[a]);
    x[b]+=gb*(lambda*inverseMass[b]);
    x[c]+=gc*(lambda*inverseMass[c]);
    x[d]+=gd*(lambda*inverseMass[d]);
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
    if (pressure+friction > 0 && !triangles.empty()) {
        for (size_t i=0;i<triangles.size();i+=3)
            triangle(triangles[i],triangles[i+1],triangles[i+2]);
    } else if (pressure+friction > 0) {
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
    sweep(hinges,[&](const Hinge& hinge) { projectHinge(hinge); });
    sweep(shear,distance);
    sweep(stretch,distance);
    for (const auto& t : tethers) {
        const auto d = x[t.particle]-x[t.anchor];
        const auto square = glm::dot(d,d);
        if (square > t.limit*t.limit) x[t.particle] = x[t.anchor]+d*(t.limit/std::sqrt(square));
    }
    reverse = !reverse;
}

void ClothPatch::advance(std::span<const vec3> air, vec3 gravity, std::span<const ClothPlane> contacts,
                         std::span<const ClothSphere> spheres, std::span<const vec3> targets) {
    if ((air.size()!=1 && air.size()!=x.size()) || !finite(gravity) ||
        !std::ranges::all_of(air,[](vec3 p) { return finite(p); }))
        throw std::invalid_argument("Cloth needs finite gravity and one air velocity or one per particle");
    if (!targets.empty() && (targets.size()!=x.size() ||
        !std::ranges::all_of(targets,[](vec3 p) { return finite(p); })))
        throw std::invalid_argument("Cloth attachment targets must be empty or match all particles");
    for (const auto& c:contacts)
        if (!finite(c.normal) || std::abs(glm::dot(c.normal,c.normal)-1.f)>1e-4f ||
            !std::isfinite(c.offset) || !std::isfinite(c.friction) || c.friction<0)
            throw std::invalid_argument("Invalid cloth collision plane");
    for (const auto& c:spheres)
        if (!finite(c.center) || !std::isfinite(c.radius) || !(c.radius>0) ||
            !std::isfinite(c.friction) || c.friction<0)
            throw std::invalid_argument("Invalid cloth collision sphere");

    predict(air,gravity);
    if (!targets.empty()) for (size_t i=0;i<x.size();++i)
        if (!inverseMass[i]) x[i]=targets[i];
    project();
    auto resolve=[&](size_t i,vec3 normal,float depth,float mu) {
        if (depth<=0 || !inverseMass[i]) return;
        x[i]+=depth*normal;
        const auto d=x[i]-prior[i];
        const auto slip=d-glm::dot(normal,d)*normal;
        x[i]-=slip*std::min(1.f,mu*depth/std::max(1e-9f,glm::length(slip)));
    };
    for (const auto& c:contacts)
        for (size_t i=0;i<x.size();++i)
            resolve(i,c.normal,c.offset-glm::dot(c.normal,x[i]),c.friction);
    for (const auto& c:spheres)
        for (size_t i=0;i<x.size();++i) {
            const auto delta=x[i]-c.center;
            const float distance=glm::length(delta);
            if (distance<c.radius)
                resolve(i,unit(delta,unit(prior[i]-c.center,{0,1,0})),c.radius-distance,c.friction);
        }
    for (size_t i=0;i<x.size();++i) {
        v[i]=(x[i]-prior[i])*float(frequency);
        if (!finite(v[i])) throw std::overflow_error("Cloth simulation diverged");
    }
}

} // namespace cosmic::simulation
