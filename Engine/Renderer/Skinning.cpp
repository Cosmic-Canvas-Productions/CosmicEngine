#include "Skinning.hpp"

#include <algorithm>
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
    const auto d = glm::dot(x,glm::cross(y,z));
    if (!finite(x) || !finite(y) || !finite(z) || !finite({m.x.w,m.y.w,m.z.w}) || !std::isfinite(d) || d == 0)
        throw std::invalid_argument("Invalid joint transform");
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
    // Normalize the inverse transpose of the blended linear map. Blending
    // two valid joints can be singular. Keep a finite normal in that case.
    const auto a = vec3(x), b = vec3(y), c = vec3(z);
    const auto dx = glm::cross(b,c);
    auto value = vec3(glm::dot(dx,n),glm::dot(glm::cross(c,a),n),glm::dot(glm::cross(a,b),n));
    if (glm::dot(a,dx)<0) value = -value;
    float length = glm::dot(value,value);
    if (!(length > 1e-20f && std::isfinite(length))) {
        value = project(*this,vec4(n,0));
        length = glm::dot(value,value);
    }
    return length > 1e-20f && std::isfinite(length) ? value/std::sqrt(length) : glm::normalize(n);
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

SkinTransform SkinWeights::evaluate(std::span<const SkinTransform> palette) const {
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
    for (size_t i = 0; i < rest.size(); ++i) {
        const auto& w = input.weights[i];
        const auto p = rest[i].position;
        const float length2 = glm::dot(rest[i].normal,rest[i].normal);
        if (!finite(p) || !(length2 > 1e-12f) || !std::isfinite(length2))
            throw std::invalid_argument("Invalid bind position or normal");
        for (unsigned j = 0; j < 4 && w.weight(j); ++j) {
            if (w.joint(j) >= input.jointCount) throw std::invalid_argument("Skin references absent joint");
            auto& box = bounds[w.joint(j)];
            box.lower = glm::min(box.lower,p);
            box.upper = glm::max(box.upper,p);
        }
    }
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
                                          std::span<const SkinTransform> next) const {
    if (!jointCount || previous.size() != jointCount || next.size() != jointCount)
        throw std::invalid_argument("Wrong skin palette size");
    for (const auto& m : next) validate(m);

    // Every blended point is in the convex hull of its joint images.
    // The same argument applies to displacement between two palettes.
    Bounds result = emptyBounds();
    float distance2 = 0, turning2 = 0;
    for (const auto& s : supports) {
        const auto& m = next[s.joint];
        const auto& old = previous[s.joint];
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
        const auto d = glm::abs(delta.point(s.center))+radius(delta,s.extent);
        const vec3 x(delta.x), y(delta.y), z(delta.z);
        const float move = glm::dot(d,d), turn = glm::dot(x,x)+glm::dot(y,y)+glm::dot(z,z);
        if (!std::isfinite(move) || !std::isfinite(turn))
            throw std::invalid_argument("Excessive joint displacement");
        distance2 = std::max(distance2,move);
        turning2 = std::max(turning2,turn);
    }
    return {result,std::sqrt(double(distance2))+0.1*std::sqrt(double(turning2))};
}

void SkinSection::apply(std::span<const Vertex> rest, std::span<const SkinWeights> weights,
                        std::span<const SkinTransform> palette, std::span<Vertex> output) const {
    if (palette.size() != jointCount || weights.size() != rest.size() || output.size() != rest.size())
        throw std::invalid_argument("Skin input size mismatch");
    for (size_t i = 0; i < rest.size(); ++i) {
        const auto m = weights[i].evaluate(palette);
        output[i] = rest[i];
        if (m == SkinTransform{}) continue;
        output[i].position = m.point(rest[i].position);
        output[i].normal = m.normal(rest[i].normal);
    }
}

} // namespace cosmic
