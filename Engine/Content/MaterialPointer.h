#pragma once

#include "Detail.h"
#include <Animation/Parameters.hpp>
#include <Assets/Material.hpp>
#include <Assets/TextureExpression.hpp>
#include <algorithm>
#include <charconv>

namespace cosmic::content::detail {

// glTF property names are resolved against the source before cgltf
// folds default values into the material. The parent must exist even
// when the addressed value has a specification-defined default.
inline animation::TargetProperty materialPointer(yyjson_val* material,std::string_view path) {
    using Target=animation::TargetProperty;
    require(yyjson_is_obj(material) && path.starts_with('/'),"Missing animation target material");
    path.remove_prefix(1);
    constexpr std::string_view expressions="extensions/COSMIC_material_maps/expressions/";
    if (path.starts_with(expressions)) {
        using Parameter=animation::Parameter;
        static_assert(Parameter::layerInputs==textureExpressionTargets.size() &&
                      Parameter::layerSteps==TextureExpressions::maxSteps);
        path.remove_prefix(expressions.size());
        const auto part=[&] {
            const auto at=path.find('/');
            require(at!=0 && at!=path.npos,"Incomplete texture layer pointer");
            const auto token=path.substr(0,at);
            path.remove_prefix(at+1);
            return token;
        };
        const auto group=part(),token=part();
        const auto input=std::ranges::find(textureExpressionTargets,group);
        uint32_t index{};
        const auto end=token.data()+token.size();
        const auto parsed=std::from_chars(token.data(),end,index);
        require(input!=textureExpressionTargets.end() && parsed.ec==std::errc{} && parsed.ptr==end &&
                (token.size()==1 || token[0]!='0') && index<TextureExpressions::maxSteps,
                "Invalid texture layer pointer");
        auto* maps=yyjson_obj_get(yyjson_obj_get(material,"extensions"),"COSMIC_material_maps");
        auto* list=yyjson_obj_getn(yyjson_obj_get(maps,"expressions"),group.data(),group.size());
        auto* sample=yyjson_arr_get(list,index);
        auto* extensions=yyjson_obj_get(sample,"extensions");
        require(yyjson_is_uint(yyjson_obj_get(sample,"index")) &&
                part()=="extensions","Expected an animated texture layer sample");
        const auto kind=part();
        require(yyjson_is_obj(yyjson_obj_getn(extensions,kind.data(),kind.size())),
                "Missing animated texture layer placement");
        Target field{};
        if (kind=="COSMIC_texture_basis" && path=="basis") field=Target::TextureBasis;
        if (kind=="KHR_texture_transform") {
            if (path=="offset") field=Target::TextureOffset;
            if (path=="scale") field=Target::TextureScale;
            if (path=="rotation") field=Target::TextureRotation;
        }
        require(field!=Target{},"Unknown texture layer placement field");
        return Parameter::layerTarget(field,uint32_t(input-textureExpressionTargets.begin()),index);
    }
    auto* parent=material;
    auto leaf=path;
    while (true) {
        const auto separator=leaf.find('/');
        if (separator==std::string_view::npos) break;
        parent=yyjson_obj_getn(parent,leaf.data(),separator);
        require(yyjson_is_obj(parent),"Missing animation target material property");
        leaf.remove_prefix(separator+1);
    }
    struct Field { std::string_view path; Target target; };
    static constexpr Field fields[]{
        {"pbrMetallicRoughness/baseColorFactor",Target::BaseColor},
        {"extensions/COSMIC_material_maps/linearColorFactor",Target::LinearColor},
        {"pbrMetallicRoughness/roughnessFactor",Target::Roughness},
        {"pbrMetallicRoughness/metallicFactor",Target::Metallic},
        {"normalTexture/scale",Target::NormalScale},
        {"occlusionTexture/strength",Target::OcclusionStrength},
        {"alphaCutoff",Target::AlphaCutoff},
        {"emissiveFactor",Target::Emission},
        {"extensions/KHR_materials_emissive_strength/emissiveStrength",Target::EmissiveStrength},
        {"extensions/KHR_materials_clearcoat/clearcoatFactor",Target::Coat},
        {"extensions/KHR_materials_clearcoat/clearcoatRoughnessFactor",Target::CoatRoughness},
        {"extensions/KHR_materials_clearcoat/clearcoatNormalTexture/scale",Target::CoatNormalScale},
        {"extensions/KHR_materials_transmission/transmissionFactor",Target::Transmission},
        {"extensions/KHR_materials_ior/ior",Target::Ior},
        {"extensions/KHR_materials_specular/specularFactor",Target::SpecularWeight},
        {"extensions/KHR_materials_specular/specularColorFactor",Target::SpecularColor},
        {"extensions/KHR_materials_volume/thicknessFactor",Target::Thickness},
        {"extensions/KHR_materials_volume/attenuationColor",Target::AttenuationColor},
        {"extensions/KHR_materials_volume/attenuationDistance",Target::AttenuationDistance},
        {"extensions/KHR_materials_sheen/sheenColorFactor",Target::SheenColor},
        {"extensions/KHR_materials_sheen/sheenRoughnessFactor",Target::SheenRoughness},
        {"extensions/KHR_materials_iridescence/iridescenceFactor",Target::Iridescence},
        {"extensions/KHR_materials_iridescence/iridescenceIor",Target::IridescenceIor},
        {"extensions/KHR_materials_iridescence/iridescenceThicknessMinimum",Target::IridescenceMin},
        {"extensions/KHR_materials_iridescence/iridescenceThicknessMaximum",Target::IridescenceMax},
        {"extensions/KHR_materials_retroreflection/retroreflectionFactor",Target::Retroreflection},
        {"extensions/KHR_materials_scatter/scatterStrengthFactor",Target::ScatterStrength},
        {"extensions/KHR_materials_scatter/multiscatterColorFactor",Target::MultiscatterColor},
        {"extensions/KHR_materials_scatter/scatterAnisotropy",Target::ScatterAnisotropy},
        {"extensions/KHR_materials_diffuse_transmission/diffuseTransmissionFactor",Target::DiffuseTransmission},
        {"extensions/KHR_materials_diffuse_transmission/diffuseTransmissionColorFactor",Target::DiffuseColor},
        {"extensions/KHR_materials_anisotropy/anisotropyStrength",Target::Anisotropy},
        {"extensions/KHR_materials_anisotropy/anisotropyRotation",Target::AnisotropyAngle},
        {"extensions/KHR_materials_dispersion/dispersion",Target::Dispersion},
        {"extensions/KHR_materials_pbrSpecularGlossiness/diffuseFactor",Target::DiffuseFactor},
        {"extensions/KHR_materials_pbrSpecularGlossiness/specularFactor",Target::SpecularFactor},
        {"extensions/KHR_materials_pbrSpecularGlossiness/glossinessFactor",Target::Glossiness},
    };
    for (const auto& field:fields) if (path==field.path) {
        // A linear RGB multiplier overrides the normalized fallback's
        // color channels. Its opacity still comes from the core VEC4.
        // Bind them separately so sampler order and crossfades cannot
        // overwrite an HDR sample with the fallback chromaticity.
        if (field.target==Target::LinearColor)
            require(yyjson_arr_size(yyjson_obj_get(parent,"linearColorFactor"))==3,
                    "Missing animated linear material RGB multiplier");
        if (field.target==Target::BaseColor || field.target==Target::DiffuseFactor) {
            auto* maps=yyjson_obj_get(yyjson_obj_get(material,"extensions"),"COSMIC_material_maps");
            if (yyjson_obj_get(maps,"linearColorFactor")) return Target::BaseOpacity;
        }
        if (field.target==Target::AttenuationDistance)
            require(yyjson_is_num(yyjson_obj_get(parent,"attenuationDistance")),
                    "Infinite attenuation distance cannot be animated");
        return field.target;
    }
    static_assert(animation::Parameter::textureInputs==materialMapCount);
    struct Socket { std::string_view path; MaterialMap map; };
    static constexpr Socket sockets[]{
        {"pbrMetallicRoughness/baseColorTexture",MaterialMap::Color},
        {"pbrMetallicRoughness/metallicRoughnessTexture",MaterialMap::Surface},
        {"normalTexture",MaterialMap::Normal},
        {"emissiveTexture",MaterialMap::Emission},
        {"occlusionTexture",MaterialMap::Occlusion},
        {"extensions/KHR_materials_clearcoat/clearcoatTexture",MaterialMap::Coat},
        {"extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture",MaterialMap::CoatRoughness},
        {"extensions/KHR_materials_clearcoat/clearcoatNormalTexture",MaterialMap::CoatNormal},
        {"extensions/KHR_materials_transmission/transmissionTexture",MaterialMap::Transmission},
        {"extensions/KHR_materials_specular/specularTexture",MaterialMap::Specular},
        {"extensions/KHR_materials_specular/specularColorTexture",MaterialMap::SpecularColor},
        {"extensions/KHR_materials_volume/thicknessTexture",MaterialMap::Thickness},
        {"extensions/KHR_materials_sheen/sheenColorTexture",MaterialMap::SheenColor},
        {"extensions/KHR_materials_sheen/sheenRoughnessTexture",MaterialMap::SheenRoughness},
        {"extensions/KHR_materials_anisotropy/anisotropyTexture",MaterialMap::Anisotropy},
        {"extensions/KHR_materials_iridescence/iridescenceTexture",MaterialMap::Iridescence},
        {"extensions/KHR_materials_iridescence/iridescenceThicknessTexture",MaterialMap::IridescenceThickness},
        {"extensions/KHR_materials_retroreflection/retroreflectionTexture",MaterialMap::Retroreflection},
        {"extensions/KHR_materials_scatter/scatterStrengthTexture",MaterialMap::ScatterStrength},
        {"extensions/KHR_materials_scatter/multiscatterColorTexture",MaterialMap::MultiscatterColor},
        {"extensions/KHR_materials_diffuse_transmission/diffuseTransmissionTexture",MaterialMap::DiffuseTransmission},
        {"extensions/KHR_materials_diffuse_transmission/diffuseTransmissionColorTexture",MaterialMap::DiffuseTransmissionColor},
        {"extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture",MaterialMap::Color},
        {"extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture",MaterialMap::Surface},
        {"extensions/COSMIC_material_maps/roughnessTexture",MaterialMap::Roughness},
        {"extensions/COSMIC_material_maps/metallicTexture",MaterialMap::Metallic},
        {"extensions/COSMIC_material_maps/opacityTexture",MaterialMap::Opacity},
        {"extensions/COSMIC_material_maps/heightTexture",MaterialMap::Height},
        {"extensions/COSMIC_material_maps/shininessTexture",MaterialMap::Shininess},
    };
    constexpr std::string_view basis="/extensions/COSMIC_texture_basis/basis";
    if (path.ends_with(basis)) {
        const auto texture=path.substr(0,path.size()-basis.size());
        for (const auto& socket:sockets) if (socket.path==texture)
            return Target(uint32_t(Target::TextureBasis)+uint32_t(socket.map));
    }
    const auto suffix=path.find("/extensions/KHR_texture_transform/");
    if (suffix!=std::string_view::npos) {
        const auto texture=path.substr(0,suffix);
        const auto property=path.substr(suffix+std::string_view("/extensions/KHR_texture_transform/").size());
        Target target{};
        if (property=="offset") target=Target::TextureOffset;
        if (property=="scale") target=Target::TextureScale;
        if (property=="rotation") target=Target::TextureRotation;
        if (target!=Target{})
            for (const auto& socket:sockets) if (socket.path==texture)
                return Target(uint32_t(target)+uint32_t(socket.map));
    }
    throw std::invalid_argument("Unknown animation pointer material property: "+std::string(path.substr(0,160)));
}

} // namespace cosmic::content::detail
