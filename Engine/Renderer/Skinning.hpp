#pragma once

#include <Assets/Mesh.hpp>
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
};
static_assert(sizeof(SkinTransform) == 48);

// Four 16-bit local joint indices, then four UNORM16 weights summing
// to 65535. Both CPU and GPU evaluate the same quantized inputs.
class SkinWeights {
public:
    SkinWeights() = default;
    static SkinWeights rigid(uint32_t joint);
    static SkinWeights blend(glm::uvec4 joints, glm::vec4 weights);
    uint32_t joint(unsigned i) const { return (indices[i/2]>>((i&1)*16)) & 65535u; }
    uint32_t weight(unsigned i) const { return (values[i/2]>>((i&1)*16)) & 65535u; }
    SkinTransform evaluate(std::span<const SkinTransform> palette) const;

private:
    uint32_t indices[2]{}, values[2]{65535u,0};
};
static_assert(sizeof(SkinWeights) == 16);

// Borrowed only for DeformationLayout construction. Each section has
// one palette. Several sections may use the same source skeleton.
struct SkinBinding {
    uint32_t primitive, jointCount;
    std::span<const SkinWeights> weights;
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
    std::vector<Support> supports;
    explicit operator bool() const { return jointCount != 0; }

    void build(std::span<const Vertex> rest, const SkinBinding& input, uint32_t first, uint32_t weights);
    Measure measure(std::span<const SkinTransform> previous, std::span<const SkinTransform> next) const;
    void apply(std::span<const Vertex> rest, std::span<const SkinWeights> weights,
               std::span<const SkinTransform> palette, std::span<Vertex> output) const;
};

} // namespace cosmic
