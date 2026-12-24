#include "Standard.hpp"
#include <Assets/Material.hpp>

#include <cmath>
#include <string>

#include "standardVS.h"
#include "cacheOverlayVS.h"
#include "standardPS.h"
#include "voxelPS.h"
#include "voxelLightingPS.h"
#include "clearVoxelsCS.h"
#include "voxelizeCS.h"
#include "integrateVoxelsCS.h"
#include "shadowVS.h"
#include "cutoutShadowVS.h"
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
#include "groupedSheetCS.h"
#include "groupedSharpSheetCS.h"
#include "groupedSharpCS.h"
#include "groupedCoatCS.h"
#include "groupedFilmCS.h"
#include "gatherFilmPS.h"
#include "gatherDirectPS.h"
#include "filteredLightingPS.h"
#include "cacheOverlayPS.h"
#include "rawCacheOverlayPS.h"
#include "swrayLightingPS.h"
#include "swrayOverlayPS.h"
#include "swreferencePS.h"
#include "swsurfaceCaptureCS.h"
#include "swsurfaceUpdateCS.h"
#include "swmediumUpdateCS.h"
#include "swcacheLightingPS.h"
#include "swgatherPS.h"
#include "swgatherFilmPS.h"
#include "swgatherDirectPS.h"
#include "swcacheOverlayPS.h"
#include "swrawCacheOverlayPS.h"
#include "resolvePS.h"
#include "lightingPS.h"
#include "gbufferVS.h"
#include "gbufferPoseVS.h"
#include "gbufferPS.h"

namespace cosmic::standard {

void validateTable(std::span<const SceneMaterial> materials, uint32_t layers) {
    for (size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        const auto p = m.parameters;
        auto invalid = [i](const char* reason) {
            throw std::invalid_argument("Standard material " + std::to_string(i) + " " + reason);
        };
        if (!(p.x >= 0 && p.x < float(layers) && p.x == std::floor(p.x)))
            invalid("has no matching texture layer");
        if (!(p.y >= 0 && p.y <= float(MaterialKind::leaf) && p.y == std::floor(p.y)))
            invalid("has an unknown shading model");
        const auto kind = MaterialKind(uint32_t(p.y));
        const bool sheet = kind == MaterialKind::textile || kind == MaterialKind::leaf;
        if (sheet != m.thinSheet || (kind == MaterialKind::emitter) != m.emissive ||
            (kind == MaterialKind::glass) != m.pane || (kind == MaterialKind::decal) != m.decal ||
            (m.pane || m.decal) != m.alphaBlend)
            invalid("has mismatched visibility and shading flags");
        if (m.pane) {
            if (!(-p.z >= 1 && -p.z <= 3 && -p.w >= 0 && -p.w <= 10000))
                invalid("has invalid glass parameters");
        } else if (!(p.z >= 0 && p.z <= 1 && p.w == m.alphaCutoff && p.w >= 0 && p.w <= 1)) {
            invalid("has invalid layer weight or coverage");
        }
    }
}

ShaderPair shaders(const Geometry& geometry) {
    const auto gbuffer = geometry.deformation ? std::span<const uint32_t>(gbufferPoseVS)
                                              : std::span<const uint32_t>(gbufferVS);
    return {
        .vertex = standardVS,
        .fragment = standardPS,
        .shadowVertex = shadowVS,
        .deferred = {resolvePS, lightingPS, gbuffer, gbufferPS},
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
            .pairedSheetGather = true,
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
        },
        .cutoutShadowVertex = cutoutShadowVS,
        .cutoutShadowFragment = cutoutShadowPS,
        .cacheOverlayVertex = cacheOverlayVS,
        .validateMaterials = validateTable,
        .streamTextures = true,
        .halfTextures = true,
        .decalHistory = true,
        .voxels = {clearVoxelsCS,voxelizeCS,integrateVoxelsCS,voxelPS,voxelLightingPS},
        .packedPoseHistory = true,
        .motionVectors = true,
        .planarPoseHistory = true,
    };
}

namespace {
float layerIndex(uint32_t layer) {
    if (layer >= (1u << 24)) throw std::invalid_argument("Texture layer exceeds material precision");
    return float(layer);
}

float unit(float value, const char* message) {
    if (!(value >= 0 && value <= 1)) throw std::invalid_argument(message);
    return value;
}

SceneMaterial sheet(uint32_t layer, MaterialKind kind, Sheet settings) {
    const auto weight = unit(settings.transmission,"Sheet transmission must be in [0,1]");
    const auto cutoff = unit(settings.cutoff,"Alpha cutoff must be in [0,1]");
    return {{layerIndex(layer),float(kind),weight,cutoff},true,false,cutoff,true};
}
} // namespace

SceneMaterial opaque(uint32_t layer, Surface settings) {
    const auto wettable = unit(settings.wettable,"Wettable fraction must be in [0,1]");
    const auto cutoff = unit(settings.cutoff,"Alpha cutoff must be in [0,1]");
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

SceneMaterial meshEmitter(uint32_t layer) {
    return {{layerIndex(layer),float(MaterialKind::emitter),0,0},true,false,0,false,true};
}

} // namespace cosmic::standard
