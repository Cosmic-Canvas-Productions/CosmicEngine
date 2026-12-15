#include "Deferred.slang"
[[vk::binding(0, 1)]] StructuredBuffer<InstanceData> instances;
#include "Lighting.slang"
#include "Medium.slang"
#ifdef COSMIC_RAY_QUERY
#include "Sampling.slang"
#endif
#ifdef COSMIC_FOG_CACHE
#include "SurfaceCache.slang"
#endif

struct FogGrid {
    float4 eye;
    uint4 dimensions;
};
[[vk::push_constant]] ConstantBuffer<FogGrid> fog;
[[vk::binding(2, 0)]] Sampler2D<float> shadowDepth;
[[vk::binding(16, 2)]] Sampler3D<float4> priorScatter;
[[vk::binding(17, 2)]] [vk::image_format("rgba16f")] RWTexture3D<float4> scatter;
[[vk::binding(18, 2)]] Sampler3D<float4> cells;
[[vk::binding(19, 2)]] [vk::image_format("rgba16f")] RWTexture3D<float4> integrated;
[[vk::binding(20, 2)]] Sampler3D<float4> volume;
[[vk::binding(21, 2)]] Texture2D<float4> sceneColor;

// Exponential cells span exactly the chord visible from each eye ray.
// Spending no samples outside the sphere also supports external cameras.
float2 fogSpan(float3 eye, float3 direction) {
    return volumeInterval(eye, direction, 150, grid[0].fogCenter.xyz, grid[0].medium.w);
}
float radialDistance(float slice, float2 span) {
    return span.x + 2 * (exp2(log2(1 + 0.5 * (span.y - span.x)) * (slice / fog.dimensions.z)) - 1);
}
float radialCoordinate(float distance, float2 span) {
    float local = clamp(distance - span.x, 0, span.y - span.x);
    return log2(1 + 0.5 * local) / max(1e-6,log2(1 + 0.5 * (span.y - span.x)));
}
float3 axialRay(float2 uv) {
    float4 ray = mul(camera.inverseViewProjection, float4(uv * 2 - 1, 0, 1));
    return ray.xyz - fog.eye.xyz * ray.w;
}

#ifndef COSMIC_RAY_QUERY
float fallbackShadow(float3 p) {
    float3 ndc = mul(grid[0].shadow, float4(p,1)).xyz;
    if (any(abs(ndc.xy) >= 1) || ndc.z <= 0) return 1;
    return shadowDepth.SampleLevel(ndc.xy * 0.5 + 0.5, 0) > ndc.z - 0.00005 ? 1 : 0;
}
#endif

#include "Scattering.slang"

[shader("compute")]
[numthreads(4,4,4)]
void injectCS(uint3 id : SV_DispatchThreadID) {
    if (any(id >= fog.dimensions.xyz)) return;
    if (grid[0].medium.x == 0 || !any(grid[0].scatter.rgb > 0)) {
        scatter[id] = 0;
        return;
    }
    float3 dims = float3(fog.dimensions.xyz);
    float3 center = (float3(id) + 0.5) / dims;
    // Jitter all three axes and reproject the center, not the jittered
    // point. Stationary cameras still explore the interior of every cell.
    float3 shift = frac(float(camera.phase & 4095) * float3(0.75487766,0.56984029,0.43857902)
                        + dot(float3(id), float3(0.06711,0.00584,0.3921))) - 0.5;
    float2 uv = center.xy + shift.xy / dims.xy;
    float3 wi = normalize(axialRay(uv));
    float2 span = fogSpan(fog.eye.xyz, wi);
    if (span.y <= span.x) {
        scatter[id] = 0;
        return;
    }
    float3 world = fog.eye.xyz + wi * radialDistance(float(id.z) + 0.5 + shift.z, span);
#ifdef COSMIC_RAY_QUERY
    SampleSequence rng = sequenceAt(id.xy, camera.phase, 11243 + id.z);
    float3 value = exposed(sampleVolume(world, wi, rng));
#else
    float3 value = exposed(sampleVolume(world, wi));
#endif
    float count = 1;
    float gain = camera.gainAndEye.x;
    if (camera.history != 0 && gain > 0.0625 && gain < 16) {
        float3 axis = normalize(axialRay(center.xy));
        float2 column = fogSpan(fog.eye.xyz, axis);
        float3 anchor = fog.eye.xyz + axis * radialDistance(float(id.z) + 0.5, column);
        float4 clip = mul(camera.previousViewProjection, float4(anchor,1));
        float3 previousRay = anchor - camera.gainAndEye.yzw;
        float d = length(previousRay);
        float2 prior = fogSpan(camera.gainAndEye.yzw, previousRay / max(d,1e-6));
        float3 uvw = float3(clip.xy * (0.5 / max(clip.w,1e-6)) + 0.5, radialCoordinate(d,prior));
        if (column.y > column.x && clip.w > 0 && d > prior.x && d < prior.y && all(uvw >= 0) && all(uvw <= 1)) {
            float4 last = priorScatter.SampleLevel(uvw, 0);
            float agreement = dot(axis, normalize(previousRay));
            float trust = smoothstep(0.94, 0.999, agreement);
            count = 1 + min(last.a, movingLightAt(world) ? 1 : 15) * trust;
            value = lerp(value, last.rgb * gain, 1 - rcp(count));
        }
    }
    scatter[id] = float4(clamp(value,0,65504), count);
}

[shader("compute")]
[numthreads(8,8,1)]
void integrateCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= fog.dimensions.xy)) return;
    float2 uv = (float2(id.xy) + 0.5) / float2(fog.dimensions.xy);
    float3 dir = normalize(axialRay(uv));
    float3 radiance = 0;
    float transmittance = 1;
    float2 span = fogSpan(fog.eye.xyz, dir);
    float d0 = span.x;
    integrated[uint3(id.xy,0)] = 0;
    float opacity = 0;
    // Store the integral at slice boundaries, including an explicit
    // transparent boundary at the eye. Integrate the constant source term
    // analytically over each interval, including height-dependent density.
    for (uint z = 0; z < fog.dimensions.z; ++z) {
        float d1 = radialDistance(float(z+1), span);
        float tau = thickness(fog.eye.y + dir.y * d0, fog.eye.y + dir.y * d1, d1-d0, grid[0].medium);
        float segment = exp(-tau);
        float w = tau < 0.002 ? tau * (1 - 0.5*tau) : 1 - segment;
        float3 source = cells.SampleLevel(float3(uv, (z + 0.5)/fog.dimensions.z), 0).rgb;
        radiance += source * (w * transmittance);
        opacity += w * transmittance;
        transmittance *= segment;
        integrated[uint3(id.xy,z+1)] = float4(radiance, opacity);
        d0 = d1;
    }
}

[shader("fragment")]
float4 fogPS(float4 position : SV_Position) : SV_Target {
    float2 uv = position.xy * camera.texel;
    float4 color = sceneColor.Load(int3(int2(position.xy),0));
    float3 axis = axialRay(uv);
    float3 ray = normalize(axis);
    float2 span = fogSpan(fog.eye.xyz, ray);
    float distance = clamp(color.a * length(axis), span.x, span.y);
    float z = (radialCoordinate(distance, span) * fog.dimensions.z + 0.5) / (fog.dimensions.z + 1);
    float4 air = volume.SampleLevel(float3(uv, z), 0);
    // Correct the low-resolution footprint at the boundary, grazing rays and
    // disocclusions. Preserve the resolved mean source over the visible chord.
    float2 y = fog.eye.y + ray.y * float2(span.x, distance);
    float tau = thickness(y.x, y.y, distance - span.x, grid[0].medium);
    float exact = exp(-tau);
    float opacity = tau < 0.002 ? tau * (1 - 0.5*tau) : 1 - exact;
    // The alpha plane stores accumulated opacity to keep small densities
    // representable in half precision instead of subtracting from one.
    air.rgb *= min(8, opacity / max(1e-7, air.a));
    air.a = exact;
    if (fog.dimensions.w == 28) return float4(air.rgb / (0.18 + air.rgb), color.a);
    if (fog.dimensions.w == 29) return float4(air.aaa, color.a);
    return float4(cameraColor(color.rgb * air.a + air.rgb), color.a);
}
