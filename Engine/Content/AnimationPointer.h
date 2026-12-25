#pragma once

#include "Detail.h"
#include "MaterialPointer.h"
#include <Animation/Parameters.hpp>
#include <Scene/LightJson.h>
#include <charconv>

namespace cosmic::content::detail {

struct NodeProperty {
    const char* extension;
    const char* name;
    animation::TargetProperty target;
};
inline constexpr NodeProperty nodeProperties[]{
    {"KHR_node_visibility","visible",animation::TargetProperty::Visible},
    {"KHR_node_selectability","selectable",animation::TargetProperty::Selectable},
    {"KHR_node_hoverability","hoverable",animation::TargetProperty::Hoverable}
};

// Resolve KHR_animation_pointer while the source JSON is available.
// The target node must remain absent in the file. The parsed channel
// can then share validation, selection and playback with native TRS.
struct AnimationPointer {
    uint32_t clip{},channel{},index{},element=UINT32_MAX;
    cgltf_animation_path_type path=cgltf_animation_path_type_invalid;
    animation::TargetProperty target{};
    uint32_t group=UINT32_MAX;
    glm::vec4 rest{};
    bool component() const {
        return target!=animation::TargetProperty{} && target!=animation::TargetProperty::MatrixTranslation &&
               !animation::Parameter{0,target}.affectsNode() && !animation::Parameter{0,target}.lightProfile();
    }
};

inline glm::vec4 lightKindReference(yyjson_val* fields) {
    scene::json::fields(fields,{"value","innerRadians","outerRadians","areaShape"});
    const glm::vec4 rest{scene::json::scalar(yyjson_obj_get(fields,"value")),
                         scene::json::scalar(yyjson_obj_get(fields,"innerRadians")),
                         scene::json::scalar(yyjson_obj_get(fields,"outerRadians")),
                         scene::json::scalar(yyjson_obj_get(fields,"areaShape"))};
    require(animation::Parameter{0,animation::TargetProperty::LightKind,0,rest}.valid(),"Invalid light type defaults");
    return rest;
}

inline std::string_view pointerPart(std::string_view& value) {
    require(value.starts_with('/'),"Invalid glTF animation pointer");
    value.remove_prefix(1);
    const auto length=value.find('/');
    const auto token=value.substr(0,length);
    value.remove_prefix(token.size());
    require(!token.empty(),"Empty glTF animation pointer member");
    return token;
}

inline uint32_t pointerIndex(std::string_view& value) {
    const auto token=pointerPart(value);
    const auto end=token.data()+token.size();
    uint32_t index{};
    const auto parsed=std::from_chars(token.data(),end,index);
    require(parsed.ec==std::errc{} && parsed.ptr==end && (token.size()==1 || token.front()!='0') &&
            index!=UINT32_MAX,"Invalid glTF animation pointer index");
    return index;
}

inline AnimationPointer animationPointer(yyjson_val* root,uint32_t clip,uint32_t channel,std::string_view value) {
    AnimationPointer result{clip,channel};
    const auto kind=pointerPart(value);
    using Target=animation::TargetProperty;
    if (kind=="materials") {
        result.index=pointerIndex(value);
        auto* material=yyjson_arr_get(yyjson_obj_get(root,"materials"),result.index);
        result.target=materialPointer(material,value);
        return result;
    }
    if (kind=="cameras") {
        result.index=pointerIndex(value);
        auto* camera=yyjson_arr_get(yyjson_obj_get(root,"cameras"),result.index);
        const auto projection=pointerPart(value);
        const auto property=pointerPart(value);
        if (projection=="perspective") {
            if (property=="aspectRatio") result.target=Target::PerspectiveAspect;
            if (property=="yfov") result.target=Target::VerticalFov;
            if (property=="znear") result.target=Target::PerspectiveNear;
            if (property=="zfar") result.target=Target::PerspectiveFar;
        } else if (projection=="orthographic") {
            if (property=="xmag") result.target=Target::OrthographicX;
            if (property=="ymag") result.target=Target::OrthographicY;
            if (property=="znear") result.target=Target::OrthographicNear;
            if (property=="zfar") result.target=Target::OrthographicFar;
        }
        // Neither the implicit viewport aspect nor an infinite far
        // plane defines a floating point property in the object model.
        auto* settings=yyjson_obj_getn(camera,projection.data(),projection.size());
        require(value.empty() && result.component() &&
                yyjson_is_num(yyjson_obj_getn(settings,property.data(),property.size())),
                "Missing or invalid animation pointer camera property");
        return result;
    }
    if (kind=="extensions" && pointerPart(value)=="KHR_lights_punctual" && pointerPart(value)=="lights") {
        result.index=pointerIndex(value);
        auto* extension=yyjson_obj_get(yyjson_obj_get(root,"extensions"),"KHR_lights_punctual");
        auto* light=yyjson_arr_get(yyjson_obj_get(extension,"lights"),result.index);
        const auto property=pointerPart(value);
        if (property=="color") result.target=Target::LightColor;
        if (property=="intensity") result.target=Target::LightIntensity;
        if (property=="range" && yyjson_is_num(yyjson_obj_get(light,"range"))) result.target=Target::LightRange;
        if (property=="spot" && yyjson_equals_str(yyjson_obj_get(light,"type"),"spot")) {
            const auto cone=pointerPart(value);
            if (cone=="innerConeAngle") result.target=Target::SpotInner;
            if (cone=="outerConeAngle") result.target=Target::SpotOuter;
        }
        require(value.empty() && light && result.component(),"Missing or invalid animation pointer light property");
        return result;
    }
    if (kind!="nodes") throw std::invalid_argument("Unsupported glTF animation target: "+std::string(kind));
    result.index=pointerIndex(value);
    auto* node=yyjson_arr_get(yyjson_obj_get(root,"nodes"),result.index);
    require(node,"Missing animation pointer node");
    const auto property=pointerPart(value);
    if (property=="extensions") {
        const auto key=pointerPart(value);
        const auto member=pointerPart(value);
        auto* extensions=yyjson_obj_get(node,"extensions");
        if (key=="COSMIC_light") {
            auto* profile=yyjson_obj_get(extensions,"COSMIC_light");
            const auto part=pointerPart(value);
            auto* fields=yyjson_obj_getn(profile,member.data(),member.size());
            auto* field=yyjson_obj_getn(fields,part.data(),part.size());
            // The glTF field pass has already checked that this reference
            // is a whole number, including decimal and exponent spellings.
            require(value.empty() && field && yyjson_is_num(yyjson_obj_get(
                    yyjson_obj_get(extensions,"KHR_lights_punctual"),"light")),"Missing animated light setting");
            if (member=="emission") {
                if (part=="decayStart") result.target=Target::DecayStart;
                if (part=="nearStart") result.target=Target::NearStart;
                if (part=="nearEnd") result.target=Target::NearEnd;
                if (part=="farStart") result.target=Target::FarStart;
                if (part=="farEnd") result.target=Target::FarEnd;
                if (part=="enabled") result.target=Target::CastLight;
                if (part=="shadows") result.target=Target::CastShadows;
                if (part=="nearEnabled") result.target=Target::NearEnabled;
                if (part=="farEnabled") result.target=Target::FarEnabled;
                if (part=="decay") result.target=Target::LightDecayMode;
                if (part=="fogIntensity") result.target=Target::FogIntensity;
                if (part=="shadowColor") result.target=Target::ShadowColor;
                if (part=="barnDoors") result.target=Target::BarnDoors;
                if (part=="volumetric") result.target=Target::Volumetric;
                if (part=="groundProjection") result.target=Target::GroundProjection;
                if (part=="frontFacingVolumetric") result.target=Target::FrontFacingVolumetric;
                for (uint32_t i=0;i<scene::json::doorFields.size();++i)
                    if (part==scene::json::doorFields[i]) result.target=Target(uint32_t(Target::LeftDoor)+i);
                if (animation::Parameter{0,result.target}.lightControl()) {
                    if (result.target==Target::ShadowColor) {
                        require(yyjson_arr_size(field)==3,"Expected a shadow RGB triple");
                        for (int i=0;i<3;++i) result.rest[i]=scene::json::scalar(yyjson_arr_get(field,size_t(i)));
                    } else if (animation::Parameter{0,result.target}.lightSwitch()) {
                        require(yyjson_is_bool(field),"Expected a boolean light setting");
                        result.rest.x=yyjson_get_bool(field) ? 1.f : 0.f;
                    } else result.rest.x=scene::json::scalar(field);
                }
                if (part=="shape" && (yyjson_equals_str(field,"rectangle") || yyjson_equals_str(field,"sphere")))
                    result.target=Target::AreaLightShape;
            }
            if (member=="kind") {
                if (part=="value") {
                    result.target=Target::LightKind;
                    result.rest=lightKindReference(fields);
                }
                if (part=="areaShape") result.target=Target::AreaLightShape;
                if (part=="innerRadians") result.target=Target::ProfileInner;
                if (part=="outerRadians") result.target=Target::ProfileOuter;
            }
            if (member=="spot") {
                if (part=="innerRadians") result.target=Target::ProfileInner;
                if (part=="outerRadians") result.target=Target::ProfileOuter;
            }
            require(animation::Parameter{0,result.target}.lightProfile(),"Unknown animated light setting");
            return result;
        }
        if (key=="COSMIC_node_visibility" && member=="value") {
            auto* initial=yyjson_obj_get(yyjson_obj_get(extensions,"COSMIC_node_visibility"),"value");
            require(yyjson_is_num(initial) && std::isfinite(float(yyjson_get_num(initial))),
                    "Missing visibility curve default");
            result.target=Target::VisibilityWeight;
            result.rest.x=float(yyjson_get_num(initial));
        }
        for (const auto& entry:nodeProperties) {
            if (key!=entry.extension || member!=entry.name) continue;
            require(yyjson_is_obj(yyjson_obj_get(extensions,entry.extension)),
                    "Missing animation pointer node extension");
            result.target=entry.target;
        }
        require(result.target!=Target{},"Unknown node extension animation pointer");
    } else if (property=="weights") {
        result.path=cgltf_animation_path_type_weights;
        if (!value.empty()) result.element=pointerIndex(value);
    } else {
        if (yyjson_obj_get(node,"matrix")) {
            require(property=="translation","A matrix node has no independent rotation or scale");
            result.target=Target::MatrixTranslation;
        }
        if (property=="translation") result.path=cgltf_animation_path_type_translation;
        else if (property=="rotation") result.path=cgltf_animation_path_type_rotation;
        else if (property=="scale") result.path=cgltf_animation_path_type_scale;
        else throw std::invalid_argument("Unknown glTF node property: "+std::string(property));
    }
    require(value.empty(),"Unexpected glTF animation pointer suffix");
    return result;
}

} // namespace cosmic::content::detail
