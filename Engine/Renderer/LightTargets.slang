#pragma once

// Alpha stores ray count or hit distance on gather, luminance moment after
// reprojection and sun visibility on local-light targets. Geometry stores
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

float brightness(float3 x) { return dot(x, float3(0.2126,0.7152,0.0722)); }
float square(float x) { return x * x; }
