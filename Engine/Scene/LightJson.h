#pragma once

#include "Json.h"
#include <Core/LightBudget.hpp>

namespace cosmic::scene::json {

inline constexpr std::array lightShapes{"punctual","rectangle","sphere","volume"};
inline constexpr std::array lightDecay{"quadratic","constant","linear","cubic"};
inline constexpr std::array doorFields{"leftBarnDoorRadians","rightBarnDoorRadians",
                                       "topBarnDoorRadians","bottomBarnDoorRadians"};

inline LightEmission readEmission(yyjson_val* source) {
    fields(source,{"shape","decay","shadows","enabled","cone","decayStart","nearEnabled","nearStart","nearEnd",
                   "farEnabled","farStart","farEnd","shadowColor","fogIntensity","volumetric","barnDoors",
                   "groundProjection","frontFacingVolumetric",
                   doorFields[0],doorFields[1],doorFields[2],doorFields[3]});
    LightEmission result;
    const auto index=[&](const auto& names,const auto* value) {
        const auto found=std::ranges::find(names,text(value));
        require(found!=names.end(),"Unknown light shape or falloff");
        return uint8_t(found-names.begin());
    };
    if (auto* value=yyjson_obj_get(source,"shape")) result.shape=LightShape(index(lightShapes,value));
    if (auto* value=yyjson_obj_get(source,"decay")) result.decay=LightDecay(index(lightDecay,value));
    const auto flag=[&](const char* key,bool initial=true) {
        const auto* value=yyjson_obj_get(source,key);
        require(!value || yyjson_is_bool(value),"Expected a boolean emission property");
        return value ? yyjson_get_bool(value) : initial;
    };
    result.shadows=flag("shadows");
    result.enabled=flag("enabled");
    result.cone=flag("cone",false);
    auto& d=result.falloff;
    d.nearEnabled=flag("nearEnabled",false);
    d.farEnabled=flag("farEnabled",false);
    const auto value=[&](const char* key) {
        auto* raw=yyjson_obj_get(source,key);
        return raw ? scalar(raw) : 0.f;
    };
    d.decayStart=value("decayStart");
    d.nearStart=value("nearStart");
    d.nearEnd=value("nearEnd");
    d.farStart=value("farStart");
    d.farEnd=value("farEnd");
    auto& controls=result.controls;
    controls.volumetric=flag("volumetric");
    controls.groundProjection=flag("groundProjection");
    controls.frontFacingVolumetric=flag("frontFacingVolumetric");
    controls.barnDoors=flag("barnDoors",false);
    if (auto* fog=yyjson_obj_get(source,"fogIntensity")) controls.fogIntensity=scalar(fog);
    if (auto* color=yyjson_obj_get(source,"shadowColor")) {
        require(yyjson_arr_size(color)==3,"Expected a shadow RGB triple");
        for (size_t i=0;i<3;++i) controls.shadowColor[i]=scalar(yyjson_arr_get(color,i));
    }
    for (size_t i=0;i<doorFields.size();++i)
        if (auto* angle=yyjson_obj_get(source,doorFields[i])) controls.doorAngles[i]=scalar(angle);
    require(result.valid(),"Invalid light emission setting");
    return result;
}

inline void writeEmission(yyjson_mut_doc* doc,yyjson_mut_val* target,const LightEmission& value,bool complete=false) {
    require(value.valid(),"Invalid light emission setting");
    allocated(yyjson_mut_obj_add_str(doc,target,"shape",lightShapes.at(size_t(value.shape))));
    allocated(yyjson_mut_obj_add_str(doc,target,"decay",lightDecay.at(size_t(value.decay))));
    allocated(yyjson_mut_obj_add_bool(doc,target,"shadows",value.shadows));
    allocated(yyjson_mut_obj_add_bool(doc,target,"enabled",value.enabled));
    if (value.cone) allocated(yyjson_mut_obj_add_bool(doc,target,"cone",true));
    const auto& controls=value.controls;
    if (complete || controls!=LightControls{}) {
        allocated(yyjson_mut_obj_add_bool(doc,target,"volumetric",controls.volumetric));
        allocated(yyjson_mut_obj_add_bool(doc,target,"groundProjection",controls.groundProjection));
        allocated(yyjson_mut_obj_add_bool(doc,target,"frontFacingVolumetric",controls.frontFacingVolumetric));
        allocated(yyjson_mut_obj_add_float(doc,target,"fogIntensity",controls.fogIntensity));
        auto* rgb=allocated(yyjson_mut_obj_add_arr(doc,target,"shadowColor"));
        for (auto v:controls.shadowColor) allocated(yyjson_mut_arr_add_float(doc,rgb,v));
        allocated(yyjson_mut_obj_add_bool(doc,target,"barnDoors",controls.barnDoors));
        for (size_t i=0;i<doorFields.size();++i)
            allocated(yyjson_mut_obj_add_float(doc,target,doorFields[i],controls.doorAngles[i]));
    }
    const auto& d=value.falloff;
    if (complete || d!=LightFalloff{}) {
        allocated(yyjson_mut_obj_add_float(doc,target,"decayStart",d.decayStart));
        allocated(yyjson_mut_obj_add_bool(doc,target,"nearEnabled",d.nearEnabled));
        allocated(yyjson_mut_obj_add_float(doc,target,"nearStart",d.nearStart));
        allocated(yyjson_mut_obj_add_float(doc,target,"nearEnd",d.nearEnd));
        allocated(yyjson_mut_obj_add_bool(doc,target,"farEnabled",d.farEnabled));
        allocated(yyjson_mut_obj_add_float(doc,target,"farStart",d.farStart));
        allocated(yyjson_mut_obj_add_float(doc,target,"farEnd",d.farEnd));
    }
}

} // namespace cosmic::scene::json
