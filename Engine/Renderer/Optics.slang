#include "CameraColor.slang"
#include "LocalExposure.slang"

[[vk::binding(0,0)]] Sampler2D<float4> primary;
[[vk::binding(1,0)]] Sampler2D<float4> secondary;
#ifdef COSMIC_AUTOMATIC_EXPOSURE
[[vk::binding(2,0)]] StructuredBuffer<float4> exposure;
#endif

struct LensPush {
    float2 texel;
    float coarseWeight;
    float tanHalfFov;
    float4 controls; // redistributed fraction, vignette, sharpening, gain
    float4 balanceR, balanceG, balanceB;
    float4 local; // inverse grid footprint in pixels, shadow and highlight slopes
};
[[vk::push_constant]] ConstantBuffer<LensPush> lens;

float3 sampleSource(float2 uv, float x, float y) {
    return primary.SampleLevel(uv + float2(x,y) * lens.texel, 0).rgb;
}

// A normalized 13-tap low-pass filter. The four interleaved cells share
// half the energy. The remaining half is a centered separable tent.
[shader("fragment")]
float4 lensReducePS(float2 uv : TEXCOORD0) : SV_Target {
    float3 c = sampleSource(uv, 0, 0) * 0.125;
    c += 0.125 * (sampleSource(uv,-1,-1) + sampleSource(uv,1,-1) +
                  sampleSource(uv,-1, 1) + sampleSource(uv,1, 1));
    c += 0.0625 * (sampleSource(uv,-2,0) + sampleSource(uv,2,0) +
                   sampleSource(uv,0,-2) + sampleSource(uv,0,2));
    c += 0.03125 * (sampleSource(uv,-2,-2) + sampleSource(uv,2,-2) +
                    sampleSource(uv,-2, 2) + sampleSource(uv,2, 2));
    return float4(cameraColor(c), 1);
}

[shader("fragment")]
float4 lensExpandPS(float2 uv : TEXCOORD0) : SV_Target {
    float3 blurred = sampleSource(uv, 0, 0) * 0.25;
    blurred += 0.125 * (sampleSource(uv,-1,0) + sampleSource(uv,1,0) +
                        sampleSource(uv,0,-1) + sampleSource(uv,0,1));
    blurred += 0.0625 * (sampleSource(uv,-1,-1) + sampleSource(uv,1,-1) +
                         sampleSource(uv,-1, 1) + sampleSource(uv,1, 1));
    float3 fine = secondary.SampleLevel(uv,0).rgb;
    return float4(cameraColor(lerp(fine,blurred,lens.coarseWeight)), 1);
}

float brightness(float3 x) { return dot(x, float3(0.2126,0.7152,0.0722)); }
float3 recoverDetail(float2 uv, float3 c) {
    // Limit overshoot near silhouettes and keep the original chromaticity.
    float4 neighbors = float4(brightness(sampleSource(uv,-1,0)), brightness(sampleSource(uv,1,0)),
                              brightness(sampleSource(uv,0,-1)), brightness(sampleSource(uv,0,1)));
    float level = brightness(c);
    float low = min(min(neighbors.x,neighbors.y), min(neighbors.z,neighbors.w));
    float high = max(max(neighbors.x,neighbors.y), max(neighbors.z,neighbors.w));
    // An isolated highlight has four similar neighbors, just like a
    // flat field. Include its own luminance in the contrast test so it
    // does not pulse when it moves between one and two sensor pixels.
    low = min(low,level);
    high = max(high,level);
    float contrast = (high - low) / (high + low + 0.004);
    float gain = lens.controls.z * (1 - smoothstep(0.35,0.9,contrast));
    float residual = level - dot(neighbors, 0.25);
    float correction = clamp(gain * residual, -0.22 * level, 0.22 * level);
    return c * (1 + correction / max(level,1e-5));
}

[shader("fragment")]
float4 lensResolvePS(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * lens.texel;
    float4 hdr = primary.Load(int3(int2(pos.xy),0));
    float3 detail = hdr.rgb;
    if (lens.controls.z > 0) detail = recoverDetail(uv,detail);
    float3 blurred = secondary.SampleLevel(uv,0).rgb;
    float3 color = lerp(detail, blurred, lens.controls.x);
    float2 ray = (uv * 2 - 1) * float2(lens.texel.y / lens.texel.x, 1) * lens.tanHalfFov;
    float cos2 = rcp(1 + dot(ray,ray));
    float falloff = lerp(1, cos2*cos2, lens.controls.y);
    color *= falloff;
    float gain = 1;
#ifdef COSMIC_AUTOMATIC_EXPOSURE
    gain = exposure[0].z;
#endif
#ifdef COSMIC_LOCAL_EXPOSURE
    if (any(lens.local.zw > 0)) gain *= localGain(pos.xy, hdr.rgb, gain, lens.local);
#endif
    color *= gain;
    float3 balanced = float3(dot(color, lens.balanceR.xyz), dot(color, lens.balanceG.xyz), dot(color, lens.balanceB.xyz));
    return float4(cameraColor(balanced), hdr.a);
}
