#pragma once

#include <Assets/Mesh.hpp>
#include <glm/mat3x3.hpp>
#include <bit>
#include <span>
#include <vector>

namespace cosmic {

// Mesh-local joint transform, after multiplying by the inverse bind matrix.
// Three affine rows in the same order used by Skinning.slang.
struct SkinTransform {
    glm::vec4 x{1,0,0,0}, y{0,1,0,0}, z{0,0,1,0};

    SkinTransform() = default;
    explicit SkinTransform(const glm::mat4& affine);
    bool operator==(const SkinTransform&) const = default;
    glm::vec3 point(glm::vec3 position) const;
    glm::vec3 normal(glm::vec3 n) const;
    glm::vec4 tangent(glm::vec4 authored,glm::vec3 posedNormal) const;
};
static_assert(sizeof(SkinTransform) == 48);

// Direct pose streams carry positions and normals. Transport the authored
// tangent through each incident triangle's change of basis.
void deformTangents(std::span<const Vertex> rest,std::span<const Vertex> posed,
                    std::span<const uint32_t> indices,uint32_t firstVertex,
                    std::span<const glm::vec4> authored,std::span<glm::vec4> result);

struct SkinElement {
    uint32_t joint;
    float weight;
};
static_assert(sizeof(SkinElement)==8);

// Four 16-bit local joint indices and four UNORM16 weights summing
// to 65535. Two impossible UNORM pairs tag float-influence ranges.
// All-zero means linear. Two full weights tag a dual-quaternion row,
// with the fourth word holding its exact float blend fraction.
class SkinWeights {
public:
    SkinWeights() = default;
    static SkinWeights rigid(uint32_t joint);
    static SkinWeights blend(glm::uvec4 joints, glm::vec4 weights);
    static SkinWeights extended(uint32_t first,uint32_t count,float dualWeight=0);
    bool dualTagged() const { return values[0]==UINT32_MAX; }
    bool extended() const { return (values[0]|values[1])==0 || dualTagged(); }
    float dualWeight() const { return dualTagged() ? std::bit_cast<float>(values[1]) : 0.f; }
    uint32_t firstElement() const { return indices[0]; }
    uint32_t elementCount() const { return indices[1]; }
    uint32_t joint(unsigned i) const { return (indices[i/2]>>((i&1)*16)) & 65535u; }
    uint32_t weight(unsigned i) const { return (values[i/2]>>((i&1)*16)) & 65535u; }
    SkinTransform evaluate(std::span<const SkinTransform> palette) const;
    SkinTransform evaluate(std::span<const SkinTransform> palette,std::span<const SkinElement> elements,
                           std::span<const glm::dmat3> bases={}) const;

private:
    uint32_t indices[2]{}, values[2]{65535u,0};
};
static_assert(sizeof(SkinWeights) == 16);

// Borrowed only for DeformationLayout construction. Each section has
// one palette. Several sections may use the same source skeleton.
struct SkinBinding {
    uint32_t primitive, jointCount;
    std::span<const SkinWeights> weights;
    std::span<const SkinElement> elements{};
};

struct SkinSection {
    struct Support {
        uint32_t joint;
        glm::vec3 center, extent;
    };
    struct Measure {
        Bounds bounds;
        double travel;
    };

    uint32_t firstJoint{}, jointCount{}, firstWeight{};
    struct DualSupport {
        uint32_t anchor{};
        double minimum=1.;
        glm::vec3 extent{};
        std::vector<uint32_t> joints;
    };
    std::vector<DualSupport> dual;
    std::vector<Support> supports;
    std::vector<SkinElement> elements;
    explicit operator bool() const { return jointCount != 0; }

    void build(std::span<const Vertex> rest, const SkinBinding& input, uint32_t first, uint32_t weights);
    Measure measure(std::span<const SkinTransform> previous, std::span<const SkinTransform> next,
                    std::span<const glm::dmat3> before={},std::span<const glm::dmat3> after={}) const;
    void apply(std::span<const Vertex> rest, std::span<const SkinWeights> weights,
               std::span<const SkinTransform> palette, std::span<Vertex> output,
               std::span<const glm::dmat3> bases={}) const;
};

} // namespace cosmic
