#pragma once

#include "Device.hpp"
#include "NativeTextures.hpp"

#include <cmath>
#include <optional>

namespace cosmic::vk {

// Surface capture and transport trace only shadow/pane instances and
// their own charts. A material that is exclusive to a camera overlay
// need not expand either compute pipeline. The initial summary is a
// compilation hint. Actual material and light tables decide eligibility.
class TransportMaterials {
public:
    std::optional<RenderProfile> select(const Geometry& geometry, const RayShaders& shaders,
                                        const RenderProfile& complete) {
        *this={};
        const auto& usage=geometry.surfaceMaterials;
        if (!shaders.surfaceMaterialMask || !complete.nativeTextures || !geometry.nativeTextures ||
            usage.sources.empty() || usage.sources.size()!=geometry.nativeTextures->layers.size()) return {};
        if (!NativeMaterialFeatures::canNarrow(complete.nativeMaps,complete.attributeFlags,
                                              complete.additionalMaterialFeatures)) return {};

        const auto& textures=*geometry.nativeTextures;
        for (size_t i=0;i<usage.sources.size();++i)
            if (usage.sources[i]) features.include(textures.layers[i]);
        RenderProfile profile=complete;
        profile.nativeMaps=features.maps;
        profile.additionalMaterialFeatures=features.additional|(complete.additionalMaterialFeatures&floatTextureFeature);
        profile.nativeTextures=features.active;
        profile.clearcoatMaterials=features.clearcoat;
        if (!usage.candidates) profile.opaqueQueries=true;
        if (!usage.alphaTests) profile.attributeFlags&=~64u;
        if (!usage.singleSided) profile.attributeFlags&=~128u;
        if (profile.nativeMaps==complete.nativeMaps &&
            profile.additionalMaterialFeatures==complete.additionalMaterialFeatures &&
            profile.nativeTextures==complete.nativeTextures &&
            profile.clearcoatMaterials==complete.clearcoatMaterials &&
            profile.opaqueQueries==complete.opaqueQueries &&
            profile.attributeFlags==complete.attributeFlags) return {};

        candidates=!profile.opaqueQueries;
        alphaTests=(profile.attributeFlags&64u)!=0;
        singleSided=(profile.attributeFlags&128u)!=0;
        supported.resize(usage.sources.size());
        refresh(textures);
        return profile;
    }

    // Called only after the texture directory replacement succeeded.
    // Recompute the subset proof without allocating or rejecting edits.
    void refresh(const NativeTextures& textures) noexcept {
        catalog=0;
        if (supported.size()!=textures.layers.size()) {
            std::ranges::fill(supported,0);
            return;
        }
        for (size_t i=0;i<supported.size();++i) {
            auto combined=features;
            combined.include(textures.layers[i]);
            supported[i]=combined==features;
        }
    }

    bool accepts(const RenderScene& scene, std::span<const PointLight> lights) {
        const auto table=scene.materials();
        if (scene.id()!=catalog || scene.materialRevision()!=revision) {
            // Check every bindable material, even for an invisible draw
            // or an unused slot that a later setMaterial could select.
            compatible=std::ranges::all_of(table,[&](const SceneMaterial& m) {
                return m.cameraOnlyOverlay() || covers(m);
            });
            catalog=scene.id();
            revision=scene.materialRevision();
        }
        if (!compatible) return false;
        // A projector may use a texture independently of ray masks.
        const auto covered=[&](uint32_t index) {
            return index==UINT32_MAX || (index<table.size() && covers(table[index]));
        };
        for (const auto& light:lights)
            if (!covered(light.projectionMaterial) || !covered(light.emitterMaterial)) return false;
        return true;
    }

private:
    bool covers(const SceneMaterial& m) const {
        const auto source=m.parameters.x;
        return source>=0 && source < double(supported.size()) && source==std::floor(source) &&
               supported[size_t(source)] && (candidates || !m.needsCoverageTest()) &&
               (alphaTests || (!m.animatedCutoff && m.alphaCutoff<=0)) && (singleSided || !m.frontOnly);
    }
    NativeMaterialFeatures features;
    std::vector<uint8_t> supported;
    bool candidates{}, alphaTests{}, singleSided{}, compatible{};
    uint64_t catalog{}, revision{};
};

} // namespace cosmic::vk
