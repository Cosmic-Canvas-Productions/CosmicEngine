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

LampVisibility lampVisibility(float3 p, float3 face, bool enabled, uint page) {
    LampVisibility result = (LampVisibility)0;
    result.anyVisible = result.allVisible = 0xffffffffu;
    if (!enabled) return result;
    uint4 header = probeBand(0);
    float3 origin = asfloat(header.xyz);
    float3 scale = asfloat(probeBand(4)).xyz;
    float3 u = (p-origin)*scale;
    if (any(u < 0) || any(u >= voxelSide)) return result;
    ProbeFootprint footprint = probeFootprint(u,face,scale);
    float sum = 0;
    result.anyVisible = 0;
    [unroll] for (uint i = 0; i < 8; ++i) {
        uint3 site = footprint.site(i);
        uint index = visibilityIndex(site,page);
        uint2 visible = uint2(field[index],field[index+1]);
        float weight = footprint.weight(site);
        if ((field[header.w+probeIndex(site)+3]&32768u) != 0) weight = 0;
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

// The eight masks bracket a shadow edge. Resolve it in the denser
// occupancy grid for small analytic lamps, without tracing a second
// scene. Preserve the broad reconstruction as the aperture grows.
float refineLampEdge(float coarse, float3 p, float3 face, float3 delta, float d2, float radius) {
    float edge = min(coarse,1-coarse);
    if (edge < .01 || dot(face,face) == 0) return coarse;
    float3 scale = asfloat(probeBand(4)).xyz;
    float size = radius*max(scale.x,max(scale.y,scale.z));
    float amount = .94*smoothstep(.01,.12,edge)*(1-smoothstep(.33,2.0,size));
    if (amount <= 0) return coarse;
    // Leave the receiving cell on the illuminated side. Re-aim at
    // the source after the offset to keep distant shadows registered.
    float3 bias = normalize(face*scale)*(dot(face,delta) < 0 ? -.9 : .9);
    float3 start = (p-asfloat(probeBand(0)).xyz)*scale+bias;
    float3 reach = delta*scale-bias;
    float count = max(abs(reach.x),max(abs(reach.y),abs(reach.z)));
    float end = min(float(voxelSide),count*(1-radius*rsqrt(d2)));
    float3 step = reach/max(count,1);
    float visible = 1;
    [loop] for (float i = 1; i < end; i += 1) {
        float3 v = start + step*i;
        if (any(v < 0) || any(v >= voxelSide)) break;
        if (field[voxelIndex(uint3(v))] != 0) { visible = 0; break; }
    }
    return lerp(coarse,visible,amount);
}
