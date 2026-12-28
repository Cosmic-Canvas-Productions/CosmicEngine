#include "Standard.hpp"
#include "Standard/Programs.hpp"
#include <Assets/Material.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "standardVS.h"
#include "pulledStandardVS.h"
#include "cacheOverlayVS.h"
#include "standardPS.h"
#include "dualTransmissionPS.h"
#include "dualCacheOverlayPS.h"
#include "dualBasicCacheOverlayPS.h"
#include "dualRawCacheOverlayPS.h"
#include "swdualCacheOverlayPS.h"
#include "swdualRawCacheOverlayPS.h"
#include "voxelPS.h"
#include "voxelLightingPS.h"
#include "clearVoxelsCS.h"
#include "voxelizeCS.h"
#include "integrateVoxelsCS.h"
#include "shadowVS.h"
#include "cutoutShadowVS.h"
#include "pulledCutoutShadowVS.h"
#include "cutoutShadowPS.h"
#include "skyPS.h"
#include "rayLightingPS.h"
#include "rayOverlayPS.h"
#include "rayVoxelLightingPS.h"
#include "rayVoxelOverlayPS.h"
#include "swrayVoxelLightingPS.h"
#include "swrayVoxelOverlayPS.h"
#include "referencePS.h"
#include "surfaceCaptureCS.h"
#include "surfaceLookupCS.h"
#include "surfaceTraceCS.h"
#include "surfaceResolveCS.h"
#include "surfaceResidentResolveCS.h"
#include "surfaceUpdateCS.h"
#include "mediumUpdateCS.h"
#include "cacheLightingPS.h"
#include "cacheInspectPS.h"
#include "swcacheInspectPS.h"
#include "selectReceiversCS.h"
#include "selectMotionCS.h"
#include "gatherPS.h"
#include "classifyCS.h"
#include "groupedCS.h"
#include "groupedBroadCS.h"
#include "groupedBasicCS.h"
#include "groupedBasicBroadCS.h"
#include "groupedBasicSharpCS.h"
#include "groupedSheetCS.h"
#include "groupedSharpSheetCS.h"
#include "groupedSharpCS.h"
#include "groupedCoatCS.h"
#include "groupedFilmCS.h"
#include "gatherFilmPS.h"
#include "gatherDirectPS.h"
#include "filteredLightingPS.h"
#include "cacheOverlayPS.h"
#include "basicCacheOverlayPS.h"
#include "rawCacheOverlayPS.h"
#include "swrayLightingPS.h"
#include "swrayOverlayPS.h"
#include "swreferencePS.h"
#include "swsurfaceCaptureCS.h"
#include "swsurfaceLookupCS.h"
#include "swsurfaceTraceCS.h"
#include "swsurfaceResolveCS.h"
#include "swsurfaceResidentResolveCS.h"
#include "swsurfaceUpdateCS.h"
#include "swmediumUpdateCS.h"
#include "swcacheLightingPS.h"
#include "swgatherPS.h"
#include "swgatherFilmPS.h"
#include "swgatherDirectPS.h"
#include "swcacheOverlayPS.h"
#include "swrawCacheOverlayPS.h"
#include "resolvePS.h"
#include "resolvePSCoated.h"
#include "resolvePSOptical.h"
#include "lightingPS.h"
#include "backgroundPS.h"
#include "depthPS.h"
#include "gbufferVS.h"
#include "gbufferPoseVS.h"
#include "pulledGBufferVS.h"
#include "pulledGBufferPoseVS.h"
#include "gbufferPS.h"
#include "gbufferPSCoated.h"
#include "gbufferPSOptical.h"

namespace cosmic::standard {

static bool sameProgram(std::span<const uint32_t> a, std::span<const uint32_t> b) noexcept {
    return a.data()==b.data() && a.size()==b.size();
}

std::span<const uint32_t> detail::materialProgram(std::span<const uint32_t> program,
                                                  uint32_t maps, uint32_t attributes, uint32_t additional) noexcept {
    // NativeMaterialFeatures maps bits 0..13 to ordinary image slots and
    // 23 to layer adjustments. Tangents, alpha tests and sidedness remain
    // specialized. Unknown future bits always use the general module.
    static_assert(baseMapCount==14);
    constexpr uint32_t baseMaps=((1u<<baseMapCount)-1u) | (1u<<23);
    constexpr uint32_t baseAttributes=16u | 64u | 128u;
    if (additional || (maps&~baseMaps) || (attributes&~baseAttributes)) return program;
    // Deferred overlays and expanded gathers own copies of their modules.
    // Check every word before specializing a non-borrowed program.
    const auto matches=[&](std::span<const uint32_t> original) {
        return sameProgram(program,original) || (program.size()==original.size() &&
            std::equal(program.begin(),program.end(),original.begin()));
    };
    if (matches(groupedCS)) return groupedBasicCS;
    if (matches(groupedBroadCS)) return groupedBasicBroadCS;
    if (matches(groupedSharpCS)) return groupedBasicSharpCS;
    if (matches(cacheOverlayPS)) return basicCacheOverlayPS;
    if (matches(dualCacheOverlayPS)) return dualBasicCacheOverlayPS;
    return program;
}

std::span<const uint32_t> detail::dualTransmissionShader(const ShaderPair& shaders) noexcept {
    const auto vertex=shaders.vertex, fragment=shaders.fragment;
    if (sameProgram(fragment,standardPS) && (sameProgram(vertex,standardVS) || sameProgram(vertex,pulledStandardVS)))
        return dualTransmissionPS;
    if (!sameProgram(vertex,cacheOverlayVS) && !sameProgram(vertex,pulledStandardVS)) return {};
    if (sameProgram(fragment,cacheOverlayPS)) return dualCacheOverlayPS;
    if (sameProgram(fragment,rawCacheOverlayPS)) return dualRawCacheOverlayPS;
    if (sameProgram(fragment,swcacheOverlayPS)) return swdualCacheOverlayPS;
    if (sameProgram(fragment,swrawCacheOverlayPS)) return swdualRawCacheOverlayPS;
    return {};
}

bool detail::standardShadows(const ShaderPair& shaders) noexcept {
    return sameProgram(shaders.shadowVertex,shadowVS) &&
           (sameProgram(shaders.cutoutShadowVertex,cutoutShadowVS) ||
            sameProgram(shaders.cutoutShadowVertex,pulledCutoutShadowVS)) &&
           sameProgram(shaders.cutoutShadowFragment,cutoutShadowPS);
}

std::span<const uint32_t> detail::backgroundOrDepth(std::span<const uint32_t> lighting,
                                                    std::span<const uint32_t> resolve,
                                                    DebugView debug, bool backgroundOnly) {
    // standard::shaders borrows these static arrays. An override of either
    // stage keeps the original programmable pass, even for an empty scene.
    if (!sameProgram(lighting,lightingPS) || (!resolve.empty() && !sameProgram(resolve,resolvePS) &&
        !sameProgram(resolve,resolvePSCoated) && !sameProgram(resolve,resolvePSOptical))) return {};
    if (debug==DebugView::Depth) return depthPS;
    if (!backgroundOnly) return {};
    // Other diagnostics can draw charts or sample lighting even on misses.
    switch (debug) {
    case DebugView::Lit:
    case DebugView::Base:
    case DebugView::Normal:
    case DebugView::Surface:
    case DebugView::Velocity:
    case DebugView::TriangleIds:
    case DebugView::DirectLight:
    case DebugView::SunVisibility:
    case DebugView::LampLight:
    case DebugView::Wireframe:
        return backgroundPS;
    default:
        return {};
    }
}

void validateTable(std::span<const SceneMaterial> materials, uint32_t layers) {
    for (size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        const auto p = m.parameters;
        auto invalid = [i](const char* reason) {
            throw std::invalid_argument("Standard material " + std::to_string(i) + " " + reason);
        };
        if (!(p.x >= 0 && p.x < float(layers) && p.x == std::floor(p.x)))
            invalid("has no matching texture layer");
        if (!(p.y >= 0 && p.y <= float(MaterialKind::transmission) && p.y == std::floor(p.y)))
            invalid("has an unknown shading model");
        const auto kind = MaterialKind(uint32_t(p.y));
        if (m.reflectanceLayer>SceneMaterial::maxReflectanceLayer ||
            (m.reflectanceLayer && (kind==MaterialKind::unlit ||
             (kind==MaterialKind::blend && p.z!=float(UnlitTexture::Disabled)))))
            invalid("has an invalid independent specular layer");
        if (!m.sampling.valid() || !glm::all(glm::greaterThanEqual(m.emission,glm::vec3(0))) ||
            !glm::all(glm::lessThanEqual(m.emission,glm::vec3(65504))))
            invalid("has invalid texture sampling or emission");
        const bool sheet = kind == MaterialKind::textile || kind == MaterialKind::leaf;
        if (sheet != m.thinSheet || (kind == MaterialKind::emitter) != m.emissive ||
            (kind == MaterialKind::glass) != m.pane || (kind == MaterialKind::decal) != m.decal ||
            (kind == MaterialKind::blend) != m.sourceAlpha || (kind == MaterialKind::transmission) != m.transmission ||
            (m.pane || m.decal || m.sourceAlpha || m.transmission) != m.alphaBlend)
            invalid("has mismatched visibility and shading flags");
        if (m.transmission && (m.castShadow || (p.z!=0 && p.z!=1) || (p.z==1 && m.alphaCutoff!=0)))
            invalid("has conflicting transmission, opacity or shadow flags");
        const bool unlitMode=kind==MaterialKind::unlit || kind==MaterialKind::blend;
        if (unlitMode) {
            if (p.z!=float(UnlitTexture::Disabled) && p.z!=float(UnlitTexture::BaseColor) &&
                p.z!=float(UnlitTexture::FrontColor))
                invalid("has an unknown unlit texture mode");
            if (p.z!=float(UnlitTexture::Disabled) &&
                (m.castShadow || m.emission!=glm::vec3(0) || m.lightingLayer || (m.sourceAlpha && m.alphaCutoff!=0)))
                invalid("mixes unlit base color with lighting, shadows or conflicting opacity");
        }
        if (m.pane) {
            if (!(-p.z >= 1 && -p.z <= 3 && -p.w >= 0 && -p.w <= 10000))
                invalid("has invalid glass parameters");
        } else if (!((unlitMode || (p.z >= 0 && p.z <= 1)) && p.w == m.alphaCutoff && validAlphaCutoff(p.w))) {
            invalid("has invalid layer weight or coverage");
        }
    }
}

ShaderPair shaders(const Geometry& geometry) {
    // Match RasterUV in Standard.slang. Untransformed inputs begin
    // after UV0/1. Remapped inputs are indexed by material-local slot.
    constexpr auto direct=12u;
    const auto wide=std::ranges::any_of(geometry.uvRanges,[](const auto& range){ return range.stride>direct; });
    // Vertex fetch resolves remapped inputs by local slot, so a palette
    // using many raw channels can still fit the indexed interpolator.
    // Samplers without a transform use UV0/1 plus up to six pairs.
    // Extension textures and independent layer operands can both address
    // higher untransformed sets, even on a plain diffuse material.
    bool pull=wide && !geometry.nativeTextures;
    if (!geometry.additionalUV.empty() && geometry.nativeTextures)
        for (const auto& layer:geometry.nativeTextures->layers) {
            if (!layer.active) continue;
            const auto& inputs=layer.factors.transforms;
            if (inputs.size()>direct || std::ranges::any_of(layer.expressions.steps,&TextureStep::direct) ||
                (inputs.empty() && wide && (layer.factors.physical.mask || !layer.expressions.steps.empty()))) {
                pull=true;
                break;
            }
        }
    using Shader=std::span<const uint32_t>;
    const Shader vertex=pull ? Shader(pulledStandardVS) : Shader(standardVS);
    const Shader gbuffer = geometry.deformation ?
        (pull ? Shader(pulledGBufferPoseVS) : Shader(gbufferPoseVS)) :
        (pull ? Shader(pulledGBufferVS) : Shader(gbufferVS));
    const bool coated=geometry.usesClearcoat();
    const bool optical=geometry.usesOpticalLayers();
    const auto resolve=optical ? std::span<const uint32_t>(resolvePSOptical) :
                       coated ? std::span<const uint32_t>(resolvePSCoated) : std::span<const uint32_t>(resolvePS);
    const auto material=optical ? std::span<const uint32_t>(gbufferPSOptical) :
                        coated ? std::span<const uint32_t>(gbufferPSCoated) : std::span<const uint32_t>(gbufferPS);
    return {
        .vertex = vertex,
        .fragment = standardPS,
        .shadowVertex = shadowVS,
        .deferred = {resolve, lightingPS, gbuffer, material},
        .skyFragment = skyPS,
        .rays = {
            .lighting = rayLightingPS, .overlay = rayOverlayPS, .reference = referencePS,
            .surfaceCapture = surfaceCaptureCS, .surfaceUpdate = surfaceUpdateCS,
            .cacheLighting = cacheLightingPS, .gather = gatherPS, .cacheOverlay = cacheOverlayPS,
            .filteredLighting = filteredLightingPS, .mediumUpdate = mediumUpdateCS,
            .gatherFilm = gatherFilmPS, .gatherDirect = gatherDirectPS, .rawCacheOverlay = rawCacheOverlayPS,
            .classify = classifyCS, .grouped = groupedCS, .groupedFilm = groupedFilmCS,
            .indexedLayers = true, .cacheInspector = cacheInspectPS, .stationaryIrradiance = true,
            .tracedSun = true, .voxelLighting = rayVoxelLightingPS, .voxelOverlay = rayVoxelOverlayPS,
            .groupedBroad = groupedBroadCS, .groupedSheet = groupedSheetCS,
            .groupedSharpSheet = groupedSharpSheetCS, .selectMotion = selectMotionCS,
            .groupedSharp = groupedSharpCS, .fixedEmitterReplay = true, .partitionedTriangles = true,
            .selectInvalidated = true, .groupedCoat = groupedCoatCS, .stationaryWithLinks = true,
            .pairedSheetGather = true, .surfaceMaterialMask = true,
            .surfaceLookup = surfaceLookupCS, .gatherMaterialMask = true,
            .surfaceTrace = surfaceTraceCS, .surfaceResolve = surfaceResolveCS,
            .surfaceResidentResolve = surfaceResidentResolveCS,
        },
        .software = {
            .lighting = swrayLightingPS, .overlay = swrayOverlayPS, .reference = swreferencePS,
            .surfaceCapture = swsurfaceCaptureCS, .surfaceUpdate = swsurfaceUpdateCS,
            .cacheLighting = swcacheLightingPS, .gather = swgatherPS, .cacheOverlay = swcacheOverlayPS,
            .filteredLighting = filteredLightingPS, .mediumUpdate = swmediumUpdateCS,
            .gatherFilm = swgatherFilmPS, .gatherDirect = swgatherDirectPS,
            .rawCacheOverlay = swrawCacheOverlayPS, .indexedLayers = true,
            .cacheInspector = swcacheInspectPS, .selectReceivers = selectReceiversCS,
            .stationaryIrradiance = true, .tracedSun = true, .voxelLighting = swrayVoxelLightingPS,
            .voxelOverlay = swrayVoxelOverlayPS, .stationaryWithLinks = true,
            .surfaceMaterialMask = true,
            .surfaceLookup = swsurfaceLookupCS, .gatherMaterialMask = true,
            .surfaceTrace = swsurfaceTraceCS, .surfaceResolve = swsurfaceResolveCS,
            .surfaceResidentResolve = swsurfaceResidentResolveCS,
        },
        .cutoutShadowVertex = pull ? Shader(pulledCutoutShadowVS) : Shader(cutoutShadowVS),
        .cutoutShadowFragment = cutoutShadowPS,
        .cacheOverlayVertex = pull ? vertex : Shader(cacheOverlayVS),
        .validateMaterials = validateTable,
        .streamTextures = true,
        .halfTextures = true,
        .decalHistory = true,
        .voxels = {clearVoxelsCS,voxelizeCS,integrateVoxelsCS,voxelPS,voxelLightingPS},
        .packedPoseHistory = true,
        .motionVectors = true,
        .planarPoseHistory = true,
        .pullRasterUVs = pull,
    };
}

namespace {
float layerIndex(uint32_t layer) {
    if (layer >= (1u << 24)) throw std::invalid_argument("Texture layer exceeds material precision");
    return float(layer);
}

float alphaThreshold(float value) {
    if (!validAlphaCutoff(value)) throw std::invalid_argument("Alpha cutoff must be finite and nonnegative");
    return value;
}

float unit(float value, const char* message) {
    if (!(value >= 0 && value <= 1)) throw std::invalid_argument(message);
    return value;
}

SceneMaterial sheet(uint32_t layer, MaterialKind kind, Sheet settings) {
    const auto weight = unit(settings.transmission,"Sheet transmission must be in [0,1]");
    const auto cutoff = alphaThreshold(settings.cutoff);
    return {{layerIndex(layer),float(kind),weight,cutoff},true,false,cutoff,true};
}
} // namespace

SceneMaterial opaque(uint32_t layer, Surface settings) {
    const auto wettable = unit(settings.wettable,"Wettable fraction must be in [0,1]");
    const auto cutoff = alphaThreshold(settings.cutoff);
    return {{layerIndex(layer),float(MaterialKind::opaque),wettable,cutoff},true,false,cutoff};
}

SceneMaterial textile(uint32_t layer, Sheet settings) {
    return sheet(layer,MaterialKind::textile,settings);
}

SceneMaterial foliage(uint32_t layer, Sheet settings) {
    return sheet(layer,MaterialKind::leaf,settings);
}

SceneMaterial glass(uint32_t layer, ThinPane settings) {
    layerIndex(layer);
    return settings.material(layer,uint32_t(MaterialKind::glass));
}

SceneMaterial decal(uint32_t layer, float opacity) {
    const auto weight = unit(opacity,"Decal opacity must be in [0,1]");
    return {{layerIndex(layer),float(MaterialKind::decal),weight,0},false,true,0,false,false,false,true};
}

SceneMaterial blend(uint32_t layer) {
    SceneMaterial material{{layerIndex(layer),float(MaterialKind::blend),float(UnlitTexture::Disabled),0},false,true};
    material.sourceAlpha=true;
    return material;
}

SceneMaterial transmission(uint32_t layer,float cutoff,bool blend) {
    alphaThreshold(cutoff);
    if (blend && cutoff!=0) throw std::invalid_argument("Choose blending or a cutout for transmission");
    SceneMaterial material{{layerIndex(layer),float(MaterialKind::transmission),blend ? 1.f : 0.f,cutoff},
                           false,true,cutoff};
    material.transmission=true;
    return material;
}

SceneMaterial unlit(uint32_t layer,glm::vec3 radiance) {
    if (!glm::all(glm::greaterThanEqual(radiance,glm::vec3(0))) ||
        !glm::all(glm::lessThanEqual(radiance,glm::vec3(65504))))
        throw std::invalid_argument("Invalid unlit surface radiance");
    SceneMaterial material{{layerIndex(layer),float(MaterialKind::unlit),float(UnlitTexture::Disabled),0},false};
    material.emission=radiance;
    return material;
}

SceneMaterial unlitColor(uint32_t layer,float cutoff,bool transparent,UnlitTexture mode) {
    alphaThreshold(cutoff);
    if (transparent && cutoff!=0) throw std::invalid_argument("Choose blending or a cutout for unlit color");
    if (mode!=UnlitTexture::BaseColor && mode!=UnlitTexture::FrontColor)
        throw std::invalid_argument("Choose a texture mode for unlit color");
    auto material=transparent ? blend(layer) : unlit(layer,glm::vec3(0));
    material.parameters.z=float(mode);
    material.parameters.w=material.alphaCutoff=cutoff;
    return material;
}

SceneMaterial meshEmitter(uint32_t layer) {
    return {{layerIndex(layer),float(MaterialKind::emitter),0,0},true,false,0,false,true};
}

} // namespace cosmic::standard
