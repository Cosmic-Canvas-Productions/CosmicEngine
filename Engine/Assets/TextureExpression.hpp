#pragma once

#include "Material.hpp"
#include <cmath>
#include <optional>
#include <string_view>

namespace cosmic {

inline constexpr std::array<std::string_view,materialMapCount+3> textureExpressionTargets{
    "baseColorTexture","surfaceTexture","normalTexture","emissiveTexture","occlusionTexture",
    "clearcoatTexture","clearcoatRoughnessTexture","clearcoatNormalTexture","transmissionTexture",
    "roughnessTexture","metallicTexture","opacityTexture","heightTexture","shininessTexture",
    "specularTexture","specularColorTexture","thicknessTexture","sheenColorTexture",
    "sheenRoughnessTexture","anisotropyTexture","iridescenceTexture","iridescenceThicknessTexture",
    "diffuseTransmissionTexture","diffuseTransmissionColorTexture","retroreflectionTexture",
    "anisotropyRotationTexture","iorTexture","transmissionFilterTexture"};

// Postfix operations on filtered, straight-alpha, linear RGBA values.
// Primary reads the socket's existing binding. Each Sample consumes one
// additional immutable image in program order. A blend combines two
// operands, or one over transparent black at the start of a nested group.
// Reverse lets a compiler evaluate the deeper subtree first without
// changing the order of the actual blend. A balanced tree of 2,048 file
// inputs needs only twelve live operands, as does any smaller tree.
struct TextureStep {
    static constexpr uint32_t sample=0, primary=32, isolated=64, reverse=128;
    static constexpr uint32_t firstBlend=1, lastBlend=31;
    static constexpr uint32_t rotation=materialMapCount, ior=rotation+1, filter=rotation+2;
    uint32_t target{},op{};
    TextureSampler sampler;
    float opacity{1};
    // Ordinary samplers address a local material slot. An additional
    // image can instead address the mesh's full 16-bit UV stream index.
    // These samples have no packed channel/complement selector, leaving
    // bits 8..23 available without growing a pack or changing an ABI.
    static constexpr uint32_t vertexFlag=1u<<24;
    bool direct() const noexcept { return bool(sampler.bits&vertexFlag); }
    uint32_t vertexStream() const noexcept { return (sampler.bits>>8)&0xffffu; }
    void bindVertexStream(uint32_t stream) noexcept {
        sampler.bits=vertexFlag|(stream<<8)|(sampler.bits&255u);
    }
    TextureSampler sampling() const noexcept {
        auto result=sampler;
        if (direct()) result.bits&=255u;
        return result;
    }
    // A file sample can use its own affine after fetching the shared UV
    // stream. Two rows of three coefficients retain shear as well as SRT.
    static constexpr std::array<float,6> identity{1,0,0,0,1,0};
    static constexpr uint32_t affineFlag=1u<<8, placementFlag=1u<<9;
    std::array<float,6> affine=identity;
    // A keyed leaf can read its vertex stream directly and keep its own
    // placement in the controller. Never decompose an already-composed
    // matrix to recover a signed, sheared or singular rest transform.
    std::optional<TextureTransform> animatedPlacement{};
    std::array<float,6> compose(const TextureTransform& input) const noexcept {
        auto result=affine;
        if (input==TextureTransform{input.source}) return result;
        const auto c=std::cos(input.rotation),s=std::sin(input.rotation);
        for (size_t j:{0u,3u}) {
            const auto x=affine[j],y=affine[j+1];
            result[j]=(x*c+y*s)*input.scale[0];
            result[j+1]=(y*c-x*s)*input.scale[1];
            result[j+2]+=x*input.offset[0]+y*input.offset[1];
        }
        return result;
    }
    std::array<float,6> restAffine() const noexcept {
        return animatedPlacement ? compose(*animatedPlacement) : affine;
    }
    bool transformed() const noexcept { return affine!=identity; }
    uint32_t encodedOp() const noexcept {
        return op | (transformed() ? affineFlag : 0u) | (animatedPlacement ? placementFlag : 0u);
    }
    bool operator==(const TextureStep&) const = default;
};

// A clear sheet normally uses base color as its transmission filter.
// FBX can supply a separate tint. Wavefront illumination 6 and 7 keep
// the diffuse contribution and distinguish constant from Fresnel loss.
struct RefractionInputs {
    static constexpr uint32_t standard=0, tinted=1, constantLoss=2, fresnelLoss=3;
    uint32_t mode{},iorChannel{},filterChannel{}; // filter 0 is RGB, 1..5 are linear scalar selectors
    TextureAdjust iorAdjust,filterAdjust;
    std::array<float,3> filter{1,1,1};
    bool operator==(const RefractionInputs&) const = default;
    bool valid(bool mappedIor,bool mappedFilter) const noexcept {
        if (mode>fresnelLoss || iorChannel>4 || filterChannel>5 ||
            !iorAdjust.valid() || !filterAdjust.valid()) return false;
        if (!mappedIor && (iorChannel || iorAdjust!=TextureAdjust{})) return false;
        if (!mappedFilter && (filterChannel || filterAdjust!=TextureAdjust{})) return false;
        if (mode==standard && (mappedFilter || filter!=RefractionInputs{}.filter)) return false;
        for (auto v:filter) if (!(v>=0 && v<=65504)) return false;
        return true;
    }
};

struct TextureExpressions {
    static constexpr uint32_t maxSteps=4096, maxStack=12;
    std::vector<TextureStep> steps;
    // Rotation is an independent scalar measured in turns. The ordinary
    // KHR anisotropy angle remains an additive offset in radians.
    uint32_t rotationChannel{};
    TextureAdjust rotationAdjust;
    float rotationScale{1};
    RefractionInputs refraction;
    // Independent color and opacity sockets. Preserve the stored RGBA
    // image, including alpha used inside a layered color expression.
    bool baseColorRGBOnly{};
    bool operator==(const TextureExpressions&) const = default;
    // Poses place the sparse animated leaves after the regular socket
    // transforms. Static file inputs consume no per-controller space.
    uint32_t placementSlot(size_t index,size_t regular) const {
        const auto& step=steps.at(index);
        if (!step.direct()) return step.sampler.coordinate();
        if (!step.animatedPlacement) return UINT32_MAX;
        auto slot=uint32_t(regular);
        for (size_t i=0;i<index;++i) slot+=steps[i].animatedPlacement.has_value();
        return slot;
    }
    bool empty() const noexcept { return steps.empty() && !baseColorRGBOnly && refraction==RefractionInputs{}; }
    bool has(uint32_t target) const noexcept {
        for (const auto& step:steps) if (step.target==target) return true;
        return false;
    }
    bool rotated() const noexcept { return has(TextureStep::rotation); }
    bool extended() const noexcept {
        return refraction!=RefractionInputs{} || (!steps.empty() && steps.back().target>=materialMapCount);
    }
    size_t images() const noexcept {
        size_t count{};
        for (const auto& step:steps) count+=step.op==TextureStep::sample;
        return count;
    }
    bool valid() const noexcept {
        if (steps.size()>maxSteps || rotationChannel>4 || !rotationAdjust.valid() ||
            !(rotationScale>=-65504 && rotationScale<=65504)) return false;
        if (!rotated() && (rotationChannel || rotationAdjust!=TextureAdjust{} || rotationScale!=1)) return false;
        if (!refraction.valid(has(TextureStep::ior),has(TextureStep::filter))) return false;
        uint32_t next{};
        for (size_t at=0;at<steps.size();) {
            const auto target=steps[at].target;
            if (target<next || target>=textureExpressionTargets.size()) return false;
            next=target+1;
            uint32_t depth{};
            bool primary=false,blended=false;
            while (at<steps.size() && steps[at].target==target) {
                const auto& step=steps[at++];
                if (step.animatedPlacement) {
                    if (step.op!=TextureStep::sample || !step.direct() ||
                        step.animatedPlacement->source!=step.vertexStream() ||
                        !step.animatedPlacement->valid()) return false;
                    for (auto v:step.restAffine()) if (!std::isfinite(v)) return false;
                }
                if (step.transformed()) {
                    if (step.op!=TextureStep::sample) return false;
                    constexpr auto limit=std::numeric_limits<float>::max();
                    for (auto v:step.affine) if (!(v>=-limit && v<=limit)) return false;
                }
                if (step.op==TextureStep::sample || step.op==TextureStep::primary) {
                    if (step.opacity!=1 || ++depth>maxStack) return false;
                    if (step.op==TextureStep::primary) {
                        if (primary || target>=materialMapCount || step.sampler.bits) return false;
                        primary=true;
                    } else if (step.direct()) {
                        if (step.sampler.bits>=(TextureStep::vertexFlag<<1) || !step.sampling().valid()) return false;
                    } else if (!step.sampler.valid() || step.sampler.channel() || step.sampler.complemented()) return false;
                } else {
                    const auto flags=step.op&(TextureStep::isolated|TextureStep::reverse);
                    const auto mode=step.op^flags;
                    if (mode<TextureStep::firstBlend || mode>TextureStep::lastBlend ||
                        !(step.opacity>0 && step.opacity<=1) || step.sampler.bits || !depth) return false;
                    if (flags&TextureStep::isolated) {
                        if (flags&TextureStep::reverse) return false;
                    } else if (--depth==0) return false;
                    blended=true;
                }
            }
            if (depth!=1 || (target<materialMapCount && (!primary || !blended))) return false;
        }
        return true;
    }
};

} // namespace cosmic
