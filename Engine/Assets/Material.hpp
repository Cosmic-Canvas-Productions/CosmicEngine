#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace cosmic {

// Alpha is a unit value, but a mask threshold may be higher. glTF uses
// the full nonnegative range, so a value above 1 hides even solid texels.
constexpr bool validAlphaCutoff(float value) noexcept {
    return value>=0 && value<=std::numeric_limits<float>::max();
}

// Standard surface identifiers shared by cooked assets and all built-in
// shader paths. Kind 2 is a self-lit surface without a sampled area source.
enum class MaterialKind : uint32_t {
    opaque = 0, glass = 1, unlit = 2, decal = 3, textile = 4, emitter = 5, leaf = 6, blend = 7,
    transmission = 8
};

// parameters.z on unlit and straight-alpha materials. Disabled preserves
// the original constant lamp and ordinary lit blend paths, respectively.
enum class UnlitTexture : uint32_t { Disabled = 0, BaseColor = 1, FrontColor = 2 };

// At most one distinct mapping per material input. UV0 and UV1 live
// on Vertex. Additional bindings have a sparse, mesh-local stream.
inline constexpr uint32_t baseMapCount=14, physicalMapCount=11;
inline constexpr uint32_t maxTextureCoordinates=baseMapCount+physicalMapCount;
// A single draw needs at most one coordinate per map. A mesh can serve
// many such draws with different materials. Use the full 16-bit source
// domain for that backing store, independent of the sampler's five bits.
inline constexpr uint32_t maxVertexTextureCoordinates=1u<<16;

// The one-based native source shares two exact 24-bit sampler words.
// X carries 15 source bits above the color sampler. Z carries the two
// high bits above the occlusion selector. Physical pages are independent.
inline constexpr uint32_t maxMaterialSources=(1u<<(15+2))-1;

// Linear native material texels. The numeric values occupy bits 29..30
// of the mip directory (NativeTextures.slang). Normalized maps continue
// using their separate 8/16-bit flag.
enum class FloatTexture : uint8_t { None, Rgba16, Rg32, Rgba32 };

// Compact sampler state shared by import, cooked materials and the
// standard shaders. The zero state keeps the normal anisotropic path.
struct TextureSampler {
    // Bits 0–7 encode filtering and wrap. Bits 8–12 select the UV stream.
    // Single-value layer inputs may select R, G, B, A or luminance in
    // bits 13–15. Zero keeps the format's usual channels (including
    // direction RG on glTF anisotropy). Bit 16 converts a scaled
    // glossiness or transparency into roughness or opacity.
    static constexpr uint32_t coordinateMask=31u<<8;
    static constexpr uint32_t channelShift=13;
    static constexpr uint32_t complement=1u<<16;
    static constexpr uint32_t secondaryFlag = 1u<<8;
    enum class Edge : uint32_t { Repeat, Clamp, Mirror };
    enum class Min : uint32_t { Trilinear, Nearest, Linear, NearestMipNearest, LinearMipNearest, NearestMipLinear };
    uint32_t bits{};
    constexpr TextureSampler() = default;
    constexpr TextureSampler(Edge s, Edge t, bool nearest, Min min)
        : bits(uint32_t(s)|(uint32_t(t)<<2)|(uint32_t(nearest)<<4)|(uint32_t(min)<<5)) {}
    constexpr Edge s() const { return Edge(bits&3); }
    constexpr Edge t() const { return Edge((bits>>2)&3); }
    constexpr bool nearestMag() const { return (bits&16)!=0; }
    constexpr Min min() const { return Min((bits>>5)&7); }
    constexpr uint32_t coordinate() const { return (bits&coordinateMask)>>8; }
    constexpr uint32_t channel() const { return (bits>>channelShift)&7u; }
    constexpr bool complemented() const { return (bits&complement)!=0; }
    constexpr bool secondary() const { return coordinate()==1; }
    constexpr bool nearestMin() const {
        return min()==Min::Nearest || min()==Min::NearestMipNearest || min()==Min::NearestMipLinear;
    }
    constexpr bool valid() const {
        return bits<(complement<<1) && channel()<=5 && coordinate()<maxTextureCoordinates &&
               s()<=Edge::Mirror && t()<=Edge::Mirror && min()<=Min::NearestMipLinear;
    }
    constexpr bool baseValid(bool scalar=false,bool allowComplement=false) const {
        return coordinate()<baseMapCount && valid() && (scalar || channel()==0) &&
               (allowComplement || !complemented());
    }
    bool operator==(const TextureSampler&) const = default;
};

// The same physical image directory is consumed by the content cooker,
// live renderer and offline pack reader. Indices are part of the pack ABI.
enum class MaterialMap : uint32_t {
    Color, Surface, Normal, Emission, Occlusion,
    Coat, CoatRoughness, CoatNormal, Transmission,
    Roughness, Metallic, Opacity, Height, Shininess,
    Specular, SpecularColor, Thickness, SheenColor, SheenRoughness, Anisotropy,
    Iridescence, IridescenceThickness, DiffuseTransmission, DiffuseTransmissionColor, Retroreflection, Count,
    // These two workflows cannot coexist on a glTF material. Each has
    // an independent linear alpha map and an independent sRGB color map.
    ScatterStrength=DiffuseTransmission, MultiscatterColor=DiffuseTransmissionColor
};
inline constexpr uint32_t materialMapCount=uint32_t(MaterialMap::Count);
static_assert(maxTextureCoordinates==materialMapCount);

static_assert(baseMapCount==uint32_t(MaterialMap::Specular));
inline constexpr uint32_t scalarMapCount=baseMapCount-uint32_t(MaterialMap::Roughness);

inline constexpr bool colorMap(MaterialMap map,bool specGloss,uint32_t channel=0) {
    return map==MaterialMap::Color || map==MaterialMap::Emission ||
           (map==MaterialMap::Surface && specGloss) || map==MaterialMap::SpecularColor ||
           (map==MaterialMap::SheenColor && !channel) || map==MaterialMap::DiffuseTransmissionColor;
}

struct ScalarBinding {
    uint32_t channel{}; // R, G, B, A or linear luminance
    bool invert{},constant{};
    float scale{1};
    TextureSampler sampler;
    bool operator==(const ScalarBinding&) const = default;
    bool valid() const noexcept {
        if (constant) return channel==0 && !invert && scale>=0 && scale<=1 && sampler==TextureSampler{};
        return channel<=4 && scale>=-65504 && scale<=65504 && sampler.baseValid(false,!invert);
    }
};

struct MaterialFilm {
    float coat{}, roughness{}, normalScale{1}, transmission{}, ior{1.5f};
    TextureSampler strengthMap, roughnessMap, normalMap, transmissionMap;
    bool operator==(const MaterialFilm&) const = default;
    bool valid() const noexcept {
        return coat>=0 && coat<=1 && roughness>=0 && roughness<=1 &&
               normalScale>=-1024 && normalScale<=1024 &&
               transmission>=0 && transmission<=1 && ior>=0 && ior<=std::numeric_limits<float>::max() &&
               strengthMap.baseValid(true) && roughnessMap.baseValid(true,true) &&
               normalMap.baseValid() && transmissionMap.baseValid(true);
    }
};

// All six rows retain linear factors, including disabled texture inputs.
// The mask distinguishes absent extensions from authored defaults.
struct MaterialOptics {
    static constexpr uint32_t specularBit=1, volumeBit=2, sheenBit=4, anisotropyBit=8,
        iridescenceBit=16, diffuseBit=32, dispersionBit=64;
    static constexpr uint32_t scatterBit=256, retroreflectionBit=512;
    static constexpr uint32_t allBits=127;
    static constexpr uint32_t transmissionBits=diffuseBit|scatterBit;
    // Unlike a glTF dielectric tint, a Wavefront Ks value is the
    // reflectance itself. This mode does not request another layer.
    static constexpr uint32_t absoluteSpecular=128;
    static constexpr float noDistance=std::numeric_limits<float>::max();
    static constexpr std::array<uint32_t,physicalMapCount> owners{
        specularBit,specularBit,volumeBit,sheenBit,sheenBit,anisotropyBit,
        iridescenceBit,iridescenceBit,transmissionBits,transmissionBits,retroreflectionBit};
    uint32_t mask{};
    std::array<TextureSampler,physicalMapCount> samplers;
    std::array<float,4> specular{1,1,1,1}; // dielectric color and strength
    std::array<float,4> absorption{1,1,1,noDistance}; // attenuation color and world distance
    std::array<float,4> sheen{}; // color and roughness
    std::array<float,4> iridescence{1.3f,100,400,0}; // IOR, min/max thickness in nm, strength
    std::array<float,4> diffuse{1,1,1,0}; // diffuse tint or multi-scatter albedo, then strength
    std::array<float,4> surface{}; // anisotropy strength and angle, thickness, dispersion

    float scatterAnisotropy{}; // Henyey–Greenstein g, distinct from the surface tangent lobe.

    float retroreflection{}; // MRM lobe weight before multiplying by the red channel.

    // Both transmission workflows require the same pair of shader
    // samplers. The full per-material mask selects their transport.
    uint32_t shaderLayers(bool animated=true) const noexcept {
        uint32_t layers=(mask&allBits) | ((mask&scatterBit) ? diffuseBit : 0u);
        // Keep authored extensions, maps and bindings intact. Only omit
        // terms that vanish identically for every possible texture sample.
        // A clip can drive any of these values away from its rest pose.
        if (!animated) {
            if (sheen[0]==0 && sheen[1]==0 && sheen[2]==0) layers&=~sheenBit;
            if (surface[0]==0) layers&=~anisotropyBit;
            if (iridescence[3]==0 || (iridescence[1]==0 && iridescence[2]==0))
                layers&=~iridescenceBit;
        }
        return layers;
    }
    bool operator==(const MaterialOptics&) const = default;
    bool valid() const noexcept {
        constexpr auto finite=[](float v) { return v>=-noDistance && v<=noDistance; };
        constexpr auto positive=[](float v) { return v>=0 && v<=noDistance; };
        constexpr auto unit=[](float v) { return v>=0 && v<=1; };
        if (mask&~(allBits|absoluteSpecular|scatterBit|retroreflectionBit) || ((mask&absoluteSpecular) && !(mask&specularBit)) ||
            (mask&transmissionBits)==transmissionBits ||
            ((mask&retroreflectionBit) ? !unit(retroreflection) : retroreflection!=0) ||
            ((mask&scatterBit) ? !(scatterAnisotropy>-1 && scatterAnisotropy<1) : scatterAnisotropy!=0))
            return false;
        for (std::size_t i=0;i<samplers.size();++i) {
            const auto sampler=samplers[i];
            if (!sampler.valid() || sampler.complemented() || (!(mask&owners[i]) && sampler.bits) ||
                (sampler.channel() && colorMap(MaterialMap(i+baseMapCount),false,sampler.channel()))) return false;
        }
        const MaterialOptics defaults{};
        if ((!(mask&specularBit) && specular!=defaults.specular) ||
            (!(mask&volumeBit) && (absorption!=defaults.absorption || surface[2]!=0)) ||
            (!(mask&sheenBit) && sheen!=defaults.sheen) ||
            (!(mask&anisotropyBit) && (surface[0]!=0 || surface[1]!=0)) ||
            (!(mask&iridescenceBit) && iridescence!=defaults.iridescence) ||
            (!(mask&transmissionBits) && diffuse!=defaults.diffuse) ||
            (!(mask&dispersionBit) && surface[3]!=0)) return false;
        for (std::size_t c=0;c<3;++c) {
            if (!positive(specular[c]) || ((mask&absoluteSpecular) && specular[c]>65504) ||
                !unit(sheen[c]) || !unit(absorption[c]) || !unit(diffuse[c])) return false;
        }
        // Reversed iridescence thickness endpoints are meaningful.
        return unit(specular[3]) && positive(absorption[3]) && absorption[3]>0 &&
               unit(sheen[3]) && unit(diffuse[3]) && positive(iridescence[0]) && iridescence[0]>=1 &&
               positive(iridescence[1]) && positive(iridescence[2]) && unit(iridescence[3]) &&
               unit(surface[0]) && finite(surface[1]) && positive(surface[2]) && positive(surface[3]);
    }
};

inline constexpr std::array opticalFactors{&MaterialOptics::specular,&MaterialOptics::absorption,
    &MaterialOptics::sheen,&MaterialOptics::iridescence,&MaterialOptics::diffuse,&MaterialOptics::surface};

// A mesh can expose many mutually exclusive finishes. Keep the original
// affine mappings on the material when baking all of them would exhaust
// vertex attributes. The sampler selects a material-local mapping, whose
// source selects one of the shared, untransformed vertex streams.
struct TextureTransform {
    uint32_t source{};
    std::array<float,2> offset{}, scale{1,1};
    float rotation{};
    bool operator==(const TextureTransform&) const = default;
    bool valid() const noexcept {
        constexpr auto finite=[](float v) { return v>=-std::numeric_limits<float>::max() &&
                                                   v<=std::numeric_limits<float>::max(); };
        return source<maxVertexTextureCoordinates && finite(rotation) && finite(offset[0]) &&
               finite(offset[1]) && finite(scale[0]) && finite(scale[1]);
    }
};

struct TextureAdjust {
    float bias{},gain{1};
    bool operator==(const TextureAdjust&) const = default;
    bool valid() const noexcept {
        constexpr float limit=std::numeric_limits<float>::max();
        return bias>=-limit && bias<=limit && gain>=-limit && gain<=limit;
    }
};

// Factors stay in linear space until the authored texel is sampled.
// The finish is roughness/metallic or specular RGB/glossiness.
struct MaterialFactors {
    std::array<float,4> color{1,1,1,1}, finish{1,1,1,1};
    float normalScale{1}, visibility{1};
    MaterialFilm film;
    std::array<ScalarBinding,scalarMapCount> scalarBindings;
    MaterialOptics physical;
    std::vector<TextureTransform> transforms;
    std::array<TextureAdjust,materialMapCount> adjust;
    float halo{1}; // Wavefront dissolve at normal incidence.
    bool operator==(const MaterialFactors&) const = default;
    bool adjusted() const noexcept {
        for (auto value:adjust) if (value!=TextureAdjust{}) return true;
        return false;
    }
    bool mapped() const noexcept { return !transforms.empty() || halo!=1 || adjusted(); }
    bool valid() const noexcept {
        if (transforms.size()>maxTextureCoordinates || !(halo>=0 && halo<=1)) return false;
        for (const auto& transform:transforms) if (!transform.valid()) return false;
        for (auto value:adjust) if (!value.valid()) return false;
        for (uint32_t i=0;i<scalarMapCount;++i) {
            const auto& map=scalarBindings[i];
            if (!map.valid() || (map.constant && i>1) || (i!=3 && map.scale<0) ||
                (map.sampler.complemented() && i!=0 && i!=2)) return false;
        }
        // Interchange materials may have an above-white diffuse gain.
        // RGB must fit the HDR attachments. Coverage is still normalized.
        for (size_t i=0;i<color.size();++i)
            if (!(color[i]>=0 && color[i]<=(i==3 ? 1.f : 65504.f))) return false;
        for (auto v:finish) if (!(v>=0 && v<=1)) return false;
        return normalScale>=-1024 && normalScale<=1024 && visibility>=0 && visibility<=1 && film.valid() && physical.valid();
    }
};

struct MaterialSampling {
    TextureSampler color, surface, normal, emission, occlusion;
    bool operator==(const MaterialSampling&) const = default;
    constexpr bool valid() const {
        return color.baseValid() && surface.baseValid() && normal.baseValid() &&
               emission.baseValid() && occlusion.baseValid(true);
    }
};

} // namespace cosmic
