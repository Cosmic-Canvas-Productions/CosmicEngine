#include "GardenMotion.hpp"
#include "GardenDetail.hpp"

#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sponza {
namespace {
using cosmic::SkinTransform;
using cosmic::SkinWeights;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using garden::tau;

struct Response {
    float flex, sway, twist, frequency;
};

Response response(Growth kind) {
    // Angular compliance (radians) for a saturated gust. The last column
    // is the free oscillation rate in Hz. Small blades flutter faster.
    switch (kind) {
    case Growth::Limb:   return {0.061f,0.038f,0.009f,0.72f};
    case Growth::Fork:   return {0.123f,0.077f,0.033f,1.18f};
    case Growth::Shoot:  return {0.166f,0.117f,0.062f,1.86f};
    case Growth::Arch:   return {0.048f,0.044f,0.013f,0.81f};
    case Growth::Vine:   return {0.181f,0.148f,0.043f,0.51f};
    case Growth::Leaf:   return {0.388f,0.262f,0.463f,4.21f};
    case Growth::Flower: return {0.220f,0.155f,0.099f,2.85f};
    case Growth::Fruit:  return {0.077f,0.091f,0.009f,1.48f};
    default: throw std::invalid_argument("Invalid plant joint");
    }
}

struct Motion {
    SkinWeights parent;
    vec3 origin, bend, sway, torsion;
    float phase, frequency, wind, ripple;
};

SkinTransform turn(const SkinTransform& m, vec3 point, vec3 angle) {
    // Local incremental rotation about an attachment. Expand parent *
    // T(p) * R * T(-p) directly into three affine rows. The quaternion's
    // scalar uses the small-angle expansion of |angle|/2 cot(|angle|/2).
    const float r2 = glm::dot(angle,angle);
    const auto q = glm::normalize(glm::quat(1-r2*(1.f/12.f+r2*(1.f/720.f)),0.5f*angle));
    const auto rotation = glm::mat3_cast(q);
    auto row = [&](vec4 v) {
        const vec3 a(v), b = a*rotation;
        return vec4(b,v.w+glm::dot(a-b,point));
    };
    SkinTransform out;
    out.x = row(m.x);
    out.y = row(m.y);
    out.z = row(m.z);
    return out;
}
} // namespace

struct GardenMotion::Plant {
    uint32_t first;
    float advection;
    std::vector<Motion> modes;
    std::vector<SkinTransform> palette;

    Plant(const PlantRig& rig, vec2 breeze) : first(rig.firstPrimitive) {
        if (rig.joints.empty() || rig.joints.front().kind != Growth::Fixed)
            throw std::invalid_argument("Missing plant root");
        const auto speed = glm::length(breeze);
        const auto wind = vec3(breeze.x,0,breeze.y)/speed;
        const auto local = glm::inverse(glm::mat3(rig.world));
        auto drag = glm::normalize(local*wind);
        auto side = glm::normalize(local*glm::cross(wind,garden::up));
        const float pressure = speed*speed/(speed*speed+26.f);
        advection = 0.73f*speed+0.35f;
        modes.reserve(rig.joints.size()-1);
        palette.resize(rig.joints.size());
        for (size_t j = 1; j < rig.joints.size(); ++j) {
            const auto& node = rig.joints[j];
            for (unsigned k = 0; k < 4; ++k)
                if (node.parent.weight(k) && node.parent.joint(k) >= j)
                    throw std::invalid_argument("Expected parent before child");
            const auto h = response(node.kind);
            const auto world = vec3(rig.world*vec4(node.origin,1));
            const float downstream = glm::dot(wind,world);
            const float crosswind = glm::dot(glm::cross(wind,garden::up),world);
            const float exposure = node.kind == Growth::Leaf ?
                0.47f+0.76f*std::abs(glm::dot(node.normal,drag)) : 1.f;
            const float gain = pressure*node.compliance*exposure;
            const float phase = glm::dot(world,vec3(3.21f,4.71f,5.63f))+float(j)*2.39996323f;
            float frequency = h.frequency*(1.f+0.213f*std::sin(phase))*tau;
            auto bend = drag, lateral = side;
            if (node.kind == Growth::Vine || node.kind == Growth::Arch) {
                // A wall shelters the cross-gallery component. Preserve the
                // along-gallery response and avoid swinging into the stone.
                bend.z *= 0.22f;
                lateral.z *= 0.22f;
            }
            const auto axis = node.axis;
            modes.push_back({node.parent,node.origin,
                glm::cross(axis,bend)*(h.flex*gain),
                glm::cross(axis,lateral)*(h.sway*gain),
                axis*(h.twist*gain),phase,frequency,
                -0.51f*downstream+0.23f*crosswind+0.37f*world.y,
                -1.73f*downstream-0.64f*crosswind-0.91f*world.y});
        }
    }

    void evaluate(double seconds) {
        if (seconds == 0) {
            std::ranges::fill(palette,SkinTransform{});
            return;
        }
        // Keep time in double precision for long replays. Adjacent plants
        // share the low-frequency field, but each joint has its own mode.
        const auto along = advection*seconds;
        const float ramp = glm::smoothstep(0.f,0.82f,float(seconds));
        for (size_t j = 0; j < modes.size(); ++j) {
            const auto& m = modes[j];
            const float wave = float(std::sin(m.wind+along*0.51));
            const float gust = float(std::sin(m.ripple+along*1.73));
            const float flutter = float(std::sin(m.phase+m.frequency*seconds+0.87*gust));
            const float torsion = float(std::sin(1.63*m.phase+1.29*m.frequency*seconds+wave));
            const float force = 0.87f+0.41f*wave+0.22f*gust;
            const auto angle = m.bend*(force+0.38f*flutter)+
                               m.sway*(0.56f*gust+0.73f*flutter)+
                               m.torsion*((0.48f+0.52f*force)*torsion);
            palette[j+1] = turn(m.parent.evaluate(palette),m.origin,ramp*angle);
        }
    }
};

GardenMotion::GardenMotion(std::span<const PlantRig> rigs, vec2 breeze) {
    if (!(glm::length(breeze) > 0 && glm::length(breeze) <= 12))
        throw std::invalid_argument("Plant motion needs a breeze of 0..12 m/s");
    plants.reserve(rigs.size());
    for (const auto& rig : rigs) plants.emplace_back(rig,breeze);
}

GardenMotion::~GardenMotion() = default;

void GardenMotion::evaluate(size_t index, double seconds) {
    plants[index].evaluate(seconds);
}

void GardenMotion::append(std::vector<cosmic::PoseUpdate>& edits) const {
    for (const auto& p : plants) {
        edits.push_back({p.first,std::span(p.palette)});
        edits.push_back({p.first+1,std::span(p.palette)});
    }
}

uint32_t GardenMotion::jointCount() const {
    uint32_t count = 0;
    for (const auto& p : plants) count += uint32_t(p.palette.size());
    return count;
}

} // namespace sponza
