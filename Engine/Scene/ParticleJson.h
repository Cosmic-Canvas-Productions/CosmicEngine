#pragma once

#include "Json.h"
#include "Particles.hpp"

#include <array>

namespace cosmic::scene::json {

namespace particle {
using E=ParticleEmitter;
inline constexpr std::pair<const char*,uint32_t E::*> counts[]={
    {"seed",&E::seed},{"rate",&E::rate},{"burst",&E::burst},{"lifetime",&E::lifetime},
    {"duration",&E::duration},{"delay",&E::delay},{"warmup",&E::warmup}
};
inline constexpr std::pair<const char*,float E::*> numbers[]={
    {"spread",&E::spread},{"drag",&E::drag},{"radius",&E::radius},{"endRadius",&E::endRadius},
    {"edge",&E::edge},{"fade",&E::fade},{"stretch",&E::stretch}
};
inline constexpr std::pair<const char*,glm::vec3 E::*> vectors[]={
    {"extent",&E::extent},{"velocity",&E::velocity},{"acceleration",&E::acceleration}
};
inline constexpr std::pair<const char*,glm::vec4 E::*> colors[]={
    {"color",&E::color},{"endColor",&E::endColor}
};
inline constexpr std::array names{"playing","paused","stopped"};
} // namespace particle

inline ParticleComponent readParticles(yyjson_val* source) {
    require(yyjson_is_obj(source),"Expected a particle object");
    ParticleState state;
    auto& e=state.emitter;
    size_t read=0;
    for (auto [key,field]:particle::counts) if (auto* value=yyjson_obj_get(source,key)) {
        require(yyjson_is_uint(value) && yyjson_get_uint(value)<=UINT32_MAX,"Expected an unsigned particle count");
        e.*field=uint32_t(yyjson_get_uint(value));
        ++read;
    }
    for (auto [key,field]:particle::numbers) if (auto* value=yyjson_obj_get(source,key)) {
        e.*field=scalar(value);
        ++read;
    }
    auto vector=[&](const char* key,auto& target) {
        if (auto* value=yyjson_obj_get(source,key)) {
            require(yyjson_arr_size(value)==size_t(target.length()),"Unexpected particle vector length");
            for (int i=0;i<target.length();++i) target[i]=scalar(yyjson_arr_get(value,size_t(i)));
            ++read;
        }
    };
    for (auto [key,field]:particle::vectors) vector(key,e.*field);
    for (auto [key,field]:particle::colors) vector(key,e.*field);
    if (auto* value=yyjson_obj_get(source,"additive")) {
        require(yyjson_is_bool(value),"Expected a particle blending flag");
        e.additive=yyjson_get_bool(value);
        ++read;
    }
    if (auto* value=yyjson_obj_get(source,"playback")) {
        const auto mode=text(value);
        const auto index=std::ranges::find(particle::names,mode);
        require(index!=particle::names.end(),"Unknown particle playback mode");
        state.playback=ParticlePlayback(index-particle::names.begin());
        ++read;
    }
    if (auto* value=yyjson_obj_get(source,"age")) {
        state.age=readId(value);
        ++read;
    }
    require(read==yyjson_obj_size(source),"Unknown or duplicate particle field");
    return ParticleComponent(state);
}

inline void writeParticles(yyjson_mut_doc* doc,yyjson_mut_val* item,const ParticleState& state) {
    auto* out=allocated(yyjson_mut_obj_add_obj(doc,item,"particles"));
    const auto& e=state.emitter;
    for (auto [key,field]:particle::counts) allocated(yyjson_mut_obj_add_uint(doc,out,key,e.*field));
    for (auto [key,field]:particle::numbers) allocated(yyjson_mut_obj_add_float(doc,out,key,e.*field));
    auto vector=[&](const char* key,const auto& value) {
        auto* array=allocated(yyjson_mut_obj_add_arr(doc,out,key));
        for (int i=0;i<value.length();++i) allocated(yyjson_mut_arr_add_float(doc,array,value[i]));
    };
    for (auto [key,field]:particle::vectors) vector(key,e.*field);
    for (auto [key,field]:particle::colors) vector(key,e.*field);
    allocated(yyjson_mut_obj_add_bool(doc,out,"additive",e.additive));
    allocated(yyjson_mut_obj_add_str(doc,out,"playback",particle::names[size_t(state.playback)]));
    if (state.age) addId(doc,out,"age",state.age);
}

} // namespace cosmic::scene::json
