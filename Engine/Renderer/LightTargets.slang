#pragma once

// Alpha stores ray count or hit distance on gather, the diffuse second
// moment or glossy RMS after reprojection, and filtered sun visibility
// on local-light targets. Only previousLocal and stableLocal carry
// surface tint in the signs of RGB. Read magnitudes for radiance.
// Geometry stores
// positive axial depth, octahedral face normal and packed history length.
[[vk::binding(8,3)]] Texture2D<float4> diffuseImage;
[[vk::binding(9,3)]] Texture2D<float4> glossyImage;
[[vk::binding(10,3)]] Texture2D<float4> localImage;
[[vk::binding(11,3)]] Texture2D<float4> previousDiffuse;
[[vk::binding(12,3)]] Texture2D<float4> previousGlossy;
[[vk::binding(13,3)]] Texture2D<float4> previousLocal;
[[vk::binding(14,3)]] Texture2D<float4> previousGuide;
[[vk::binding(15,3)]] Texture2D<float4> stableDiffuse;
[[vk::binding(16,3)]] Texture2D<float4> stableGlossy;
[[vk::binding(17,3)]] Texture2D<float4> stableLocal;
[[vk::binding(18,3)]] Texture2D<float4> lightGuide;
[[vk::binding(19,3)]] Texture2D<float4> tempDiffuse;
[[vk::binding(20,3)]] Texture2D<float4> tempGlossy;
[[vk::binding(21,3)]] Texture2D<float4> filteredLocal;

struct LightSamples {
    float4 diffuse : SV_Target0;
    float4 glossy : SV_Target1;
};

// Each aligned 2x2 quad has one guaranteed fresh sample. Permute the
// four phases so the selected pixel never locks to a Sobol quadrant.
uint2 lightingPartner(uint2 pixel, uint phase) {
    uint2 base = pixel & ~1u;
    uint2 bits = (base >> 1u) ^ (phase & uint2(0x55555555u,0xaaaaaaaau));
    return base + (countbits(bits) & 1u);
}

float brightness(float3 x) { return dot(x, float3(0.2126,0.7152,0.0722)); }
float square(float x) { return x * x; }

// Decode only accumulated or filtered light. On a fresh gather the sign
// signals a borrowed sample and the magnitude holds a ray budget.
float diffuseMoment(float encoded) {
    return encoded < 0 ? square(encoded) : encoded;
}
