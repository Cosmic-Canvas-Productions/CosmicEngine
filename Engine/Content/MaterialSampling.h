#pragma once

#include <Content/Library.hpp>

namespace cosmic::content::detail {

inline TextureSampler mapSampler(const Pixels& pixels, MaterialMap map) {
    const auto& s=pixels.sampling;
    const auto& f=pixels.native.factors;
    if (size_t(map)>=baseMapCount) return f.physical.samplers.at(size_t(map)-baseMapCount);
    switch (map) {
    case MaterialMap::Color: return s.color;
    case MaterialMap::Surface: return s.surface;
    case MaterialMap::Normal: return s.normal;
    case MaterialMap::Emission: return s.emission;
    case MaterialMap::Occlusion: return s.occlusion;
    case MaterialMap::Coat: return f.film.strengthMap;
    case MaterialMap::CoatRoughness: return f.film.roughnessMap;
    case MaterialMap::CoatNormal: return f.film.normalMap;
    case MaterialMap::Transmission: return f.film.transmissionMap;
    default: return f.scalarBindings.at(size_t(map)-size_t(MaterialMap::Roughness)).sampler;
    }
}

} // namespace cosmic::content::detail
