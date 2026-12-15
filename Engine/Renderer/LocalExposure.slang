#pragma once

// The depth coordinate is log2(luminance / middle gray) in the resolved
// camera buffer. Motion of the global meter therefore never shifts the grid.
static const int gridBins = 64;
static const float gridSpacing = 0.75;
static const float gridFloor = -24.0;

float exposureIndex(float3 rgb) {
    float luminance = dot(rgb, float3(0.2126,0.7152,0.0722));
    float stops = log2(max(luminance / 0.18, exp2(gridFloor)));
    return clamp((stops - gridFloor) / gridSpacing, 0, float(gridBins - 1));
}

#ifdef COSMIC_LOCAL_EXPOSURE
[[vk::binding(3,0)]] Sampler3D<float4> exposureGrid;

// Soft knee around middle gray and a shoulder on the correction. The
// shoulder leaves room for light sources and does not lift absolute black.
float localCurve(float stops, float slope, float limit) {
    float x = max(stops - 0.5, 0);
    float gain = slope * x * x / (x + 0.5);
    return gain * rsqrt(1 + gain * gain / (limit * limit));
}

float localGain(float2 pixel, float3 original, float globalGain, float4 settings) {
    float z = (exposureIndex(original) + 0.5) / gridBins;
    float4 cell = exposureGrid.SampleLevel(float3(pixel * settings.xy, z), 0);
    float mean = cell.z / max(cell.w, 1e-6);
    float isolated = cell.y > 1e-6 ? cell.x / cell.y : mean;
    // A broad average limits gradient reversals around boundaries. Rare
    // outliers, e.g. a specular glint, retain more of their local contrast.
    float support = cell.y / max(cell.w, 1e-6);
    float agreement = lerp(0.35, 0.8, smoothstep(0.01, 0.22, support));
    float base = lerp(mean, isolated, agreement) + log2(max(globalGain, 1e-12));
    return exp2(localCurve(-base, settings.z, 3) - localCurve(base, settings.w, 4));
}
#endif
