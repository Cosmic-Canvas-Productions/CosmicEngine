#pragma once

#include <Assets/TextureExpression.hpp>
#include "TextureAddress.h"
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace cosmic::content::detail {

// Match NativeTextures.slang. Decode and filter color inputs before
// compositing. Intermediates are linear, unassociated floating-point RGBA.
inline glm::vec3 blendLayerRgb(uint32_t mode,glm::vec3 a,glm::vec3 b) {
    const auto luminance=[](glm::vec3 v) { return .3f*v.x+.59f*v.y+.11f*v.z; };
    const auto minimum=[](glm::vec3 v) { return std::min({v.x,v.y,v.z}); };
    const auto maximum=[](glm::vec3 v) { return std::max({v.x,v.y,v.z}); };
    const auto span=[&](glm::vec3 v) { return maximum(v)-minimum(v); };
    const auto saturation=[&](glm::vec3 v,float level) {
        const float delta=span(v);
        return delta>0 ? (v-minimum(v))*(level/delta) : glm::vec3(0);
    };
    const auto luminosity=[&](glm::vec3 v,float level) {
        v+=level-luminance(v);
        const auto lo=minimum(v),hi=maximum(v);
        if (lo<0) v=level+(v-level)*(level/(level-lo));
        if (hi>1) v=level+(v-level)*((1-level)/(hi-level));
        return v;
    };
    switch (mode) {
    case 11:return luminance(b)<luminance(a) ? b : a;
    case 16:return luminance(b)>luminance(a) ? b : a;
    case 27:return luminosity(saturation(b,span(a)),luminance(a));
    case 28:return luminosity(saturation(a,span(b)),luminance(a));
    case 29:return luminosity(b,luminance(a));
    case 30:return luminosity(a,luminance(b));
    }
    const auto channel=[&](float x,float y) {
        const auto burn=[](float v,float u){return u>0 ? std::max(0.f,1-(1-v)/u) : 0.f;};
        const auto dodge=[](float v,float u){return u<1 ? std::min(1.f,v/(1-u)) : float(v>0);};
        const auto hard=[](float v,float u){return u<=.5f ? 2*v*u : 1-2*(1-v)*(1-u);};
        switch (mode) {
        case 2:case 15:return std::min(1.f,x+y);
        case 3:return x*y;
        case 4:return std::min(1.f,2*x*y);
        case 8:return std::min(x,y);
        case 9:return burn(x,y);
        case 10:return std::max(0.f,x+y-1);
        case 12:return std::max(x,y);
        case 13:return 1-(1-x)*(1-y);
        case 14:return dodge(x,y);
        case 17: {
            const float d=x<=.25f ? ((16*x-12)*x+4)*x : std::sqrt(x);
            return y<=.5f ? x-(1-2*y)*x*(1-x) : x+(2*y-1)*(d-x);
        }
        case 18:return hard(x,y);
        case 19:return y<=.5f ? burn(x,2*y) : dodge(x,2*y-1);
        case 20:return std::clamp(x+2*y-1,0.f,1.f);
        case 21:return y<=.5f ? std::min(x,2*y) : std::max(x,2*y-1);
        case 22:return float(x+y>=1);
        case 23:return std::abs(x-y);
        case 24:return x+y-2*x*y;
        case 25:return std::max(0.f,x-y);
        case 26:return y>0 ? std::min(1.f,x/y) : float(x>0);
        case 31:return hard(y,x);
        default:return y;
        }
    };
    return {channel(a.r,b.r),channel(a.g,b.g),channel(a.b,b.b)};
}

inline glm::vec4 blendLayer(glm::vec4 a,glm::vec4 b,uint32_t op,float weight,uint32_t seed) {
    if (op&TextureStep::reverse) std::swap(a,b);
    const auto mode=op&31u;
    if (mode==7) {
        seed^=seed>>16;
        seed*=0x7feb352du;
        seed^=seed>>15;
        seed*=0x846ca68bu;
        seed^=seed>>16;
        return float(seed>>8)*(1.f/16777216.f)<b.a*weight ? b : a;
    }
    if (op&TextureStep::isolated) return {glm::vec3(b),b.a*weight};
    if (mode==6) return glm::mix(a,b,weight);
    const float alpha=b.a*weight;
    if (alpha<=0) return a;
    const auto under=a.a*(1-alpha);
    const auto value=glm::mix(glm::vec3(b),blendLayerRgb(mode,a,b),a.a);
    return {(alpha*value+under*glm::vec3(a))/(alpha+under),alpha+under};
}

// Dither is stable across preview sizes, anchored to the file texel
// rather than frame or screen position. The runtime evaluates actual
// mesh UVs. Swatches use a single unit square for every named UV set.
inline uint32_t layerSeed(uint32_t pixel,uint32_t side,uint32_t width,uint32_t height,uint32_t instruction,
                          const TextureStep* source=nullptr) {
    if (source && (source->transformed() || source->animatedPlacement)) {
        const auto texel=[](float v,uint32_t size,TextureSampler::Edge edge) {
            return nearestWrappedTexel(wrapTextureAxis(v,edge),size,edge);
        };
        const float u=(float(pixel%side)+.5f)/float(side),v=(float(pixel/side)+.5f)/float(side);
        const auto m=source->restAffine();
        const auto x=texel(m[0]*u+m[1]*v+m[2],width,source->sampler.s());
        const auto y=texel(m[3]*u+m[4]*v+m[5],height,source->sampler.t());
        return y*width+x+instruction*0x9e3779b9u;
    }
    const auto x=(2*(pixel%side)+1)*width/(2*side);
    const auto y=(2*(pixel/side)+1)*height/(2*side);
    return y*width+x+instruction*0x9e3779b9u;
}

} // namespace cosmic::content::detail
