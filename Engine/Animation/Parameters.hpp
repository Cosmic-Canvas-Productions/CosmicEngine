#pragma once

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <tuple>

namespace cosmic::animation {

// Values are in the author's units. Conversion into camera projection,
// radiance or surface data happens at the consumer, after interpolation.
// The numeric order is stored in the packed rig and captured poses.
enum class TargetProperty : uint32_t {
    PerspectiveAspect=1, VerticalFov, PerspectiveNear, PerspectiveFar,
    OrthographicX, OrthographicY, OrthographicNear, OrthographicFar,
    LightColor, LightIntensity, LightRange, SpotInner, SpotOuter, MatrixTranslation,
    Visible, Selectable, Hoverable, VisibilityWeight,
    DecayStart=19, NearStart, NearEnd, FarStart, FarEnd, CastLight, CastShadows,
    NearEnabled, FarEnabled, LightDecayMode, AreaLightShape, ProfileInner, ProfileOuter,
    BaseColor=32, Roughness, Metallic, NormalScale, OcclusionStrength, AlphaCutoff,
    Emission, EmissiveStrength, Coat, CoatRoughness, CoatNormalScale, Transmission, Ior,
    SpecularWeight, SpecularColor, Thickness, AttenuationColor, AttenuationDistance,
    SheenColor, SheenRoughness, Iridescence, IridescenceIor, IridescenceMin, IridescenceMax,
    DiffuseTransmission, DiffuseColor, Anisotropy, AnisotropyAngle, Dispersion,
    DiffuseFactor, SpecularFactor, Glossiness,
    ScatterStrength, MultiscatterColor, ScatterAnisotropy, Retroreflection,
    LinearColor, BaseOpacity,
    LightKind=96, FogIntensity, ShadowColor, BarnDoors, LeftDoor, RightDoor, TopDoor, BottomDoor, Volumetric,
    GroundProjection, FrontFacingVolumetric,
    // These ranges each have room for 32 MaterialMap sockets.
    TextureOffset=128, TextureScale=160, TextureRotation=192, TextureBasis=224
};

// COSMIC_light kind values match the FBX LightType property.
enum class LampType : uint32_t { Point, Directional, Spot, Area, Volume };

struct Parameter {
    uint32_t node{};
    TargetProperty target{};
    uint64_t resource{};
    // Color and intensity must remain separately recoverable for a
    // black light or zero intensity. LightKind preserves the base type,
    // latent half angles and area shape even on a point light. Other
    // component defaults come from the live scene so editing still works.
    glm::vec4 reference{};
    auto key() const { return std::tuple(node,target,resource); }
    bool camera() const { return target>=TargetProperty::PerspectiveAspect && target<=TargetProperty::OrthographicFar; }
    bool lightControl() const {
        return target>=TargetProperty::FogIntensity && target<=TargetProperty::FrontFacingVolumetric;
    }
    bool lightSwitch() const {
        return target==TargetProperty::BarnDoors || target==TargetProperty::Volumetric ||
               target==TargetProperty::GroundProjection || target==TargetProperty::FrontFacingVolumetric;
    }
    bool lightProfile() const {
        return target==TargetProperty::LightKind || lightControl() ||
               (target>=TargetProperty::DecayStart && target<=TargetProperty::ProfileOuter);
    }
    bool light() const {
        return lightProfile() || (target>=TargetProperty::LightColor && target<=TargetProperty::SpotOuter);
    }
    bool parameterCurves() const { return target==TargetProperty::VisibilityWeight || light() || material(); }
    bool nodeSwitch() const { return target>=TargetProperty::Visible && target<=TargetProperty::Hoverable; }
    bool affectsNode() const { return nodeSwitch() || target==TargetProperty::VisibilityWeight; }
    uint8_t nodeBit() const {
        if (target==TargetProperty::VisibilityWeight) return 1;
        return nodeSwitch() ? uint8_t(1u<<(unsigned(target)-unsigned(TargetProperty::Visible))) : uint8_t(0);
    }
    static constexpr unsigned textureInputs=25;
    static constexpr uint32_t firstTexture=uint32_t(TargetProperty::TextureOffset);
    // The packed parameter uses a 32-bit target. Keep the existing low
    // byte for the field and map, and identify an expression operand by
    // its local instruction index. Other material groups cannot shift it.
    static constexpr uint32_t layerTag=1u<<24,layerSteps=4096,layerInputs=textureInputs+3;
    static constexpr TargetProperty layerTarget(TargetProperty field,uint32_t map,uint32_t step) {
        return TargetProperty(layerTag|(step<<8)|(uint32_t(field)+map));
    }
    bool textureLayer() const {
        const auto value=uint32_t(target);
        return value>=layerTag && value<layerTag+(layerSteps<<8) && (value&255)>=firstTexture;
    }
    uint32_t layerStep() const { return (uint32_t(target)-layerTag)>>8; }
    bool texture() const {
        return (uint32_t(target)>=firstTexture && uint32_t(target)<firstTexture+128) || textureLayer();
    }
    uint32_t textureIndex() const { return uint32_t(target)%32; }
    TargetProperty textureField() const { return TargetProperty(uint32_t(target)&224u); }
    bool material() const {
        return (target>=TargetProperty::BaseColor && target<=TargetProperty::BaseOpacity) ||
               (texture() && textureIndex()<(textureLayer() ? layerInputs : textureInputs));
    }
    unsigned width() const {
        if (texture()) {
            if (textureField()==TargetProperty::TextureBasis) return 4;
            return textureField()==TargetProperty::TextureRotation ? 1u : 2u;
        }
        switch (target) {
        case TargetProperty::BaseColor:
        case TargetProperty::BaseOpacity:
        case TargetProperty::DiffuseFactor:
            return 4;
        case TargetProperty::MatrixTranslation:
        case TargetProperty::LightColor:
        case TargetProperty::ShadowColor:
        case TargetProperty::Emission:
        case TargetProperty::LinearColor:
        case TargetProperty::SpecularColor:
        case TargetProperty::AttenuationColor:
        case TargetProperty::SheenColor:
        case TargetProperty::DiffuseColor:
        case TargetProperty::MultiscatterColor:
        case TargetProperty::SpecularFactor:
            return 3;
        default: return 1;
        }
    }
    static constexpr float pi=3.14159265358979323846f;
    bool valid() const {
        if (material()) {
            if (!resource) return false;
            if (target==TargetProperty::AlphaCutoff)
                return reference==glm::vec4(0) || reference==glm::vec4(1,0,0,0);
            if (target!=TargetProperty::Emission && target!=TargetProperty::EmissiveStrength)
                return reference==glm::vec4(0);
            for (int i=0;i<4;++i)
                if (!std::isfinite(reference[i]) || reference[i]<0 || (i<3 && reference[i]>1)) return false;
            return true;
        }
        if (target==TargetProperty::VisibilityWeight)
            return !resource && std::isfinite(reference.x) && reference==glm::vec4(reference.x,0,0,0);
        if (nodeSwitch() || target==TargetProperty::MatrixTranslation) return !resource && reference==glm::vec4(0);
        if (lightControl()) {
            if (resource || !validValue(reference) || reference.w!=0) return false;
            if (target!=TargetProperty::ShadowColor && (reference.y!=0 || reference.z!=0)) return false;
            if (lightSwitch())
                return reference.x==0 || reference.x==1;
            return true;
        }
        if (target==TargetProperty::LightKind)
            return !resource && validValue(reference) && std::trunc(reference.x)==reference.x &&
                   reference.y>=0 && reference.z>=reference.y && reference.z<=pi &&
                   (reference.w==0 || reference.w==1);
        if (light()) {
            for (int i=0;i<4;++i)
                if (!std::isfinite(reference[i]) || reference[i]<0 || (i<3 && reference[i]>1)) return false;
            return !resource;
        }
        return camera() && !resource && reference==glm::vec4(0);
    }
    bool validValue(glm::vec4 value) const {
        if (nodeSwitch()) return value.x==0 || value.x==1;
        if (target==TargetProperty::VisibilityWeight) return std::isfinite(value.x);
        if (target==TargetProperty::MatrixTranslation) return true;
        if (material()) {
            // Accessor decoding and clip validation already check finite
            // values including all tangents. Check endpoint domains here.
            if (texture()) return true;
            switch (target) {
            case TargetProperty::NormalScale:
            case TargetProperty::CoatNormalScale:
            case TargetProperty::AnisotropyAngle:
                return true;
            case TargetProperty::EmissiveStrength:
            case TargetProperty::AlphaCutoff:
            case TargetProperty::Ior:
            case TargetProperty::Thickness:
            case TargetProperty::IridescenceMin:
            case TargetProperty::IridescenceMax:
            case TargetProperty::Dispersion:
                return value.x>=0;
            case TargetProperty::SpecularColor: return value.x>=0 && value.y>=0 && value.z>=0;
            case TargetProperty::LinearColor:
                return value.x>=0 && value.y>=0 && value.z>=0 &&
                       value.x<=65504 && value.y<=65504 && value.z<=65504;
            case TargetProperty::IridescenceIor: return value.x>=1;
            case TargetProperty::ScatterAnisotropy: return value.x>-1 && value.x<1;
            case TargetProperty::AttenuationDistance: return value.x>0;
            default:
                for (unsigned i=0;i<width();++i) if (value[i]<0 || value[i]>1) return false;
                return true;
            }
        }
        switch (target) {
        case TargetProperty::LightColor:
            for (int i=0;i<3;++i) if (value[i]<0 || value[i]>1) return false;
            return true;
        case TargetProperty::ShadowColor:
            for (int i=0;i<3;++i) if (!(value[i]>=0 && std::isfinite(value[i]))) return false;
            return true;
        case TargetProperty::FogIntensity: return value.x>=0 && std::isfinite(value.x);
        case TargetProperty::LeftDoor:
        case TargetProperty::RightDoor:
        case TargetProperty::TopDoor:
        case TargetProperty::BottomDoor:
        case TargetProperty::BarnDoors:
        case TargetProperty::Volumetric:
        case TargetProperty::GroundProjection:
        case TargetProperty::FrontFacingVolumetric:
        case TargetProperty::CastLight:
        case TargetProperty::CastShadows:
        case TargetProperty::NearEnabled:
        case TargetProperty::FarEnabled:
            return std::isfinite(value.x);
        case TargetProperty::LightKind: return value.x>=0 && value.x<=float(LampType::Volume);
        case TargetProperty::LightDecayMode: return value.x>=0 && value.x<=3;
        case TargetProperty::AreaLightShape: return value.x>=0 && value.x<=1;
        case TargetProperty::ProfileInner:
        case TargetProperty::ProfileOuter:
            return value.x>=0 && value.x<=pi;
        case TargetProperty::DecayStart:
        case TargetProperty::NearStart:
        case TargetProperty::NearEnd:
        case TargetProperty::FarStart:
        case TargetProperty::FarEnd:
        case TargetProperty::LightIntensity:
        case TargetProperty::OrthographicNear:
            return value.x>=0;
        case TargetProperty::SpotInner: return value.x>=0 && value.x<pi*.5f;
        case TargetProperty::SpotOuter: return value.x>0 && value.x<=pi*.5f;
        case TargetProperty::VerticalFov: return value.x>0 && value.x<pi;
        case TargetProperty::OrthographicX:
        case TargetProperty::OrthographicY: return value.x!=0;
        default: return value.x>0;
        }
    }
};

// A missing channel contributes the current rest value. Store the
// weighted sample and its influence separately, including across an
// interrupted blend where neither endpoint need still be available.
struct ParameterValue {
    static constexpr uint32_t stride=5;
    glm::vec4 sample{};
    float influence{};
    float apply(float rest) const { return sample.x+(1-influence)*rest; }
    double apply(double rest) const { return sample.x+(1-double(influence))*rest; }
    glm::vec2 apply(glm::vec2 rest) const { return glm::vec2(sample)+(1-influence)*rest; }
    glm::vec3 apply(glm::vec3 rest) const { return glm::vec3(sample)+(1-influence)*rest; }
    glm::vec4 apply(glm::vec4 rest) const { return sample+(1-influence)*rest; }
};

} // namespace cosmic::animation
