#pragma once
// A dense, camera-independent visibility grid and one first-order
// directional irradiance record per 4^3 cells. The first eight words
// locate the grid in world space. Keep the allocation in VoxelLighting
// consistent with these constants.
static const uint voxelSide = 128;
static const uint probeSide = voxelSide/4;
static const uint voxelCount = voxelSide*voxelSide*voxelSide;
static const uint voxelHeader = 8;
static const uint probeWords = 12;
static const uint firstBounce = probeWords*probeSide*probeSide*probeSide;
// Separate pages keep the sky and sun reads contiguous on scenes with
// no local light. Each pair of signed HDR coefficients shares a word.
static const uint lampOffset = voxelCount+2*firstBounce;
static const uint visibilityOffset = lampOffset+firstBounce;
static const uint staticOffset = visibilityOffset+2*probeSide*probeSide*probeSide;
uint lampIndex(uint probe) {
    return voxelHeader+lampOffset+(probe-voxelHeader-voxelCount)/2;
}
uint cellIndex(uint3 cell, uint side) {
    return cell.x + side*(cell.y + side*cell.z);
}
uint voxelIndex(uint3 cell) { return voxelHeader+cellIndex(cell,voxelSide); }
uint probeIndex(uint3 probe) { return voxelHeader+voxelCount+cellIndex(probe,probeSide)*probeWords; }

#ifdef COSMIC_VOXEL_BUILD
[[vk::binding(13,0)]] RWStructuredBuffer<uint> field;
#else
[[vk::binding(13,0)]] StructuredBuffer<uint> field;
#endif
// Additional pages follow the optional copy of the static geometry.
// The fourth scale component stores the length of that copy in words.
uint visibilityIndex(uint3 site, uint page) {
    uint start = visibilityOffset;
    if (page != 0) start = staticOffset+uint(asfloat(field[7]))+(page-1)*2*probeSide*probeSide*probeSide;
    return voxelHeader+start+2*cellIndex(site,probeSide);
}
uint4 probeBand(uint first) {
    return uint4(field[first],field[first+1],field[first+2],field[first+3]);
}

// The low and high words hold normalized sky and sun responses,
// independent of HDR camera range. Signed fixed point with 14 fractional
// bits also works on devices without the shaderFloat16 feature.
float4 skyBand(uint4 value) { return float4(asint(value<<16)>>16)/16384; }
float4 sunBand(uint4 value) { return float4(asint(value)>>16)/16384; }
float4 lampBand(uint first) {
    uint2 packed = uint2(field[first],field[first+1]);
    // Upper halves of binary32 retain a full exponent and seven fraction
    // bits. Conversion needs no 16-bit arithmetic on the device.
    return asfloat(uint4(packed<<16,packed&0xffff0000u));
}
struct IrradianceSample {
    float4 skyR, skyG, skyB, red, green, blue;
    float4 lampR, lampG, lampB;
    float3 lamps(float3 n) {
        float4 basis = float4(n,1);
        return max(0,float3(dot(lampR,basis),dot(lampG,basis),dot(lampB,basis)));
    }
    float3 visibility(float3 n) {
        float4 basis = float4(n,1);
        return saturate(float3(dot(skyR,basis),dot(skyG,basis),dot(skyB,basis)));
    }
    float3 bounce(float3 n) {
        float4 basis = float4(n,1);
        return max(0,float3(dot(red,basis),dot(green,basis),dot(blue,basis)));
    }
};

// Light transport and lamp visibility must agree on which side of a
// surface owns the lookup. A zero face denotes participating media.
struct ProbeFootprint {
    float3 u, normal, blend;
    uint3 base;
    bool medium;
    uint3 site(uint i) { return base+(uint3(i,i>>1,i>>2)&1); }
    float weight(uint3 position) {
        float3 w = lerp(1-blend,blend,float3(position-base));
        float3 delta = float3(position*4)+2.5-u;
        return w.x*w.y*w.z * (medium ? 1 : smoothstep(-1.0,1.0,dot(normal,delta)));
    }
};

ProbeFootprint probeFootprint(float3 u, float3 face, float3 scale) {
    ProbeFootprint result;
    result.u = u;
    result.medium = dot(face,face) == 0;
    // Scale displacement and plane normals in opposite ways.
    float3 offsetNormal = result.medium ? 0 : normalize(face*scale);
    result.normal = result.medium ? 0 : normalize(face/scale);
    float3 f = clamp((u+offsetNormal*1.25-2.5)*.25,0,probeSide-1.0001);
    result.base = uint3(f);
    result.blend = f - result.base;
    return result;
}

IrradianceSample probeLighting(float3 p, float3 face, uint source, float3 origin, float3 scale, bool local) {
    float3 u = (p-origin)*scale;
    IrradianceSample result = (IrradianceSample)0;
    if (any(u < 0) || any(u >= voxelSide)) {
        result.skyR.w = result.skyG.w = result.skyB.w = 1;
        return result;
    }
    ProbeFootprint footprint = probeFootprint(u,face,scale);
    float sum = 0;
    [loop] for (uint i = 0; i < 8; ++i) {
        uint3 site = footprint.site(i);
        uint first = source+probeIndex(site);
        uint4 red = probeBand(first);
        float4 skyR = skyBand(red);
        if (skyR.w < 0) continue;
        uint4 green = probeBand(first+4), blue = probeBand(first+8);
        float weight = footprint.weight(site);
        result.skyR += skyR*weight;
        result.skyG += skyBand(green)*weight;
        result.skyB += skyBand(blue)*weight;
        result.red += sunBand(red)*weight;
        result.green += sunBand(green)*weight;
        result.blue += sunBand(blue)*weight;
        if (local) {
            uint index = lampIndex(first);
            result.lampR += lampBand(index)*weight;
            result.lampG += lampBand(index+2)*weight;
            result.lampB += lampBand(index+4)*weight;
        }
        sum += weight;
    }
    float inv = 1/max(sum,1e-4);
    result.skyR *= inv;
    result.skyG *= inv;
    result.skyB *= inv;
    result.red *= inv;
    result.green *= inv;
    result.blue *= inv;
    result.lampR *= inv;
    result.lampG *= inv;
    result.lampB *= inv;
    return result;
}

#ifndef COSMIC_VOXEL_BUILD
IrradianceSample probeLighting(float3 p, float3 face) {
    // Word 3 selects the most recently completed set of coefficients.
    uint4 origin = probeBand(0);
    return probeLighting(p,face,origin.w,asfloat(origin.xyz),asfloat(probeBand(4)).xyz,grid[0].skyFrame.z > 0);
}
#endif
