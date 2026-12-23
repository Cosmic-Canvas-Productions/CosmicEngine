#pragma once
#include "IrradianceVolume.slang"

// Each probe stores one bit per lamp. Reconstruct the visibility of all
// candidates from the same eight probes and discard fully blocked lights
// before evaluating their BRDF or mesh area.
struct LampVisibility {
    uint2 anyVisible, allVisible;
    uint4 x0, x1, y0, y1;
    float4 low, high;
    float fraction(uint index) {
        uint word = index>>5, b = 1u << (index&31u);
        if ((allVisible[word]&b) != 0) return 1;
        if ((anyVisible[word]&b) == 0) return 0;
        uint4 a = word == 0 ? x0 : y0;
        uint4 c = word == 0 ? x1 : y1;
        return saturate(dot(low,float4((a>>(index&31u))&1u))+
                        dot(high,float4((c>>(index&31u))&1u)));
    }
};

LampVisibility lampVisibility(float3 p, float3 face, bool enabled) {
    LampVisibility result = (LampVisibility)0;
    result.anyVisible = result.allVisible = 0xffffffffu;
    if (!enabled) return result;
    float3 origin = asfloat(probeBand(0)).xyz;
    float3 scale = asfloat(probeBand(4)).xyz;
    float3 u = (p-origin)*scale;
    if (any(u < 0) || any(u >= voxelSide)) return result;
    ProbeFootprint footprint = probeFootprint(u,face,scale);
    float sum = 0;
    result.anyVisible = 0;
    [unroll] for (uint i = 0; i < 8; ++i) {
        uint3 site = footprint.site(i);
        uint index = visibilityIndex(site);
        uint2 visible = uint2(field[index],field[index+1]);
        float weight = footprint.weight(site);
        if ((field[probeIndex(site)+3]&32768u) != 0) weight = 0;
        if (weight > 0) {
            result.anyVisible |= visible;
            result.allVisible &= visible;
        }
        if (i < 4) {
            result.low[i] = weight;
            result.x0[i] = visible.x;
            result.y0[i] = visible.y;
        } else {
            result.high[i&3] = weight;
            result.x1[i&3] = visible.x;
            result.y1[i&3] = visible.y;
        }
        sum += weight;
    }
    if (sum < 1e-4) result.anyVisible = result.allVisible = 0xffffffffu;
    float inv = 1/max(1e-4,sum);
    result.low *= inv;
    result.high *= inv;
    return result;
}
