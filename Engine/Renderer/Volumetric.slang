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
    return volumeInterval(eye,direction,cameraInterval(cameraForward(),direction).y,
                          grid[0].fogCenter.xyz,grid[0].medium.w);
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
    return parallelCamera() ? cameraForward() : ray.xyz - fog.eye.xyz * ray.w;
}
float3 fogOrigin(float2 uv) {
    if (!parallelCamera()) return fog.eye.xyz;
    return pixelOrigin(fog.eye.xyz,mul(camera.inverseViewProjection,float4(uv*2-1,1,1)));
}

#ifndef COSMIC_RAY_QUERY
float fallbackShadow(float3 p) {
    float3 ndc = mul(grid[0].shadow, float4(p,1)).xyz;
    if (any(abs(ndc.xy) >= 1) || ndc.z <= 0) return 1;
    return shadowDepth.SampleLevel(ndc.xy * 0.5 + 0.5, 0) > ndc.z - 0.00005 ? 1 : 0;
}
#endif

#include "Scattering.slang"

// Each camera pixel looks up the volume at its own lit depth. Store a
// conservative bound on this lookup in the first plane of the integral
// before it is needed for integration. Respect finite and off-center fog:
// the same view depth need not land on the same slice in adjacent columns.
groupshared uint lastSlice;

[shader("compute")]
[numthreads(8,8,1)]
void fogBoundsCS(uint3 tile : SV_GroupID, uint3 lane : SV_GroupThreadID) {
    if (all(lane.xy == 0)) lastSlice = 0;
    GroupMemoryBarrierWithGroupSync();
    uint2 size = uint2(round(rcp(camera.texel)));
    uint2 lo = (tile.xy * size) / fog.dimensions.xy;
    uint2 hi = ((tile.xy + 1) * size + fog.dimensions.xy - 1) / fog.dimensions.xy;
    float furthest = 0;
    for (uint y = lo.y + lane.y; y < hi.y; y += 8)
        for (uint x = lo.x + lane.x; x < hi.x; x += 8) {
            uint2 p = uint2(x,y);
            float3 axis = axialRay((float2(p) + 0.5) * camera.texel);
            float2 span = fogSpan(fogOrigin((float2(p)+.5)*camera.texel),normalize(axis));
            float z = sceneColor.Load(int3(p,0)).a;
            furthest = max(furthest, radialCoordinate(z * length(axis), span));
        }
    InterlockedMax(lastSlice, uint(ceil(furthest * fog.dimensions.z)));
    GroupMemoryBarrierWithGroupSync();
    if (all(lane.xy == 0)) integrated[tile] = float4(float(lastSlice),0,0,0);
}

bool hiddenCell(uint3 id) {
    // All pixels in the 3x3 neighborhood may sample this column through
    // trilinear filtering. Retain two extra slices for camera motion.
    float limit = 0;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 p = clamp(int2(id.xy) + int2(x,y), 0, int2(fog.dimensions.xy) - 1);
            limit = max(limit, volume.Load(int4(p,0,0)).r);
        }
    return float(id.z) >= limit + 2;
}

[shader("compute")]
[numthreads(4,4,4)]
void injectCS(uint3 id : SV_DispatchThreadID) {
    if (any(id >= fog.dimensions.xyz)) return;
    if (grid[0].medium.x == 0 || !any(grid[0].scatter.rgb > 0)) {
        scatter[id] = 0;
        return;
    }
    if (hiddenCell(id)) {
        // Reject reprojected footprints that straddle an unlit cell.
        scatter[id] = float4(0,0,0,-4096);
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
    float3 eye = fogOrigin(uv);
    float2 span = fogSpan(eye,wi);
    if (span.y <= span.x) {
        scatter[id] = 0;
        return;
    }
    float3 world = eye + wi * radialDistance(float(id.z) + 0.5 + shift.z, span);
    float3 accumulated = 0;
    float g = grid[0].scatter.w;
    float3 previous = wi;
    float maxChange = 0;
    float missed = 0;
    float count = 1;
    float gain = camera.gainAndEye.x;
    if (camera.history != 0 && gain > 0.0625 && gain < 16) {
        float3 axis = normalize(axialRay(center.xy));
        float3 columnOrigin = fogOrigin(center.xy);
        float2 column = fogSpan(columnOrigin,axis);
        float3 anchor = columnOrigin + axis * radialDistance(float(id.z) + 0.5, column);
        float4 clip = mul(camera.previousViewProjection, float4(anchor,1));
        float3 previousRay = anchor - camera.gainAndEye.yzw;
        float d = length(previousRay);
        float3 oldEye = camera.gainAndEye.yzw;
        if (parallelCamera()) {
            float3 priorAxis = -normalize(camera.previousViewProjection[2].xyz);
            d = dot(previousRay,priorAxis);
            previousRay = priorAxis*d;
            oldEye = anchor-previousRay;
        }
        float2 prior = fogSpan(oldEye,previousRay / max(d,1e-6));
        float3 uvw = float3(clip.xy * (0.5 / max(clip.w,1e-6)) + 0.5, radialCoordinate(d,prior));
        if (column.y > column.x && clip.w > 0 && d > prior.x && d < prior.y && all(uvw >= 0) && all(uvw <= 1)) {
            float4 last = priorScatter.SampleLevel(uvw, 0);
            float3 previousAxis = normalize(previousRay);
            float agreement = dot(axis, previousAxis);
            float trust = smoothstep(0.94, 0.999, agreement);
            count = 1 + clamp(last.a, 0, movingLightAt(world) ? 1 : 15) * trust;
            accumulated = last.rgb * gain;
            if (count > 1 && g != 0 && any(fog.eye.xyz != camera.gainAndEye.yzw)) {
                // Transport the jitter with the ray, so rotation and a
                // stationary eye never introduce angular noise.
                previous = normalize(wi + (previousAxis-axis));
                // Maximum of HG(old,w)/HG(new,w) over all unit w.
                // Bound it before sampling any lights so a bright random
                // direction cannot change the history weight.
                float z = abs(g)*length(wi-previous)/(1-g*g);
                float t = sqrt(1+z*z)+z;
                maxChange = t*t*t-1;
                count = min(count, 1 + rcp(max(maxChange,1e-5)));
            }
        }
    }
#ifdef COSMIC_FOG_CACHE
    // Interleave slow-changing scattering with fresh samples in coherent
    // pairs of depth slices. Rest at most one frame in every four.
    uint block = hash32((id.x >> 2) + (id.y >> 2)*191u + (id.z >> 1)*10123u + (camera.phase >> 2)*613u);
    bool rest = ((camera.phase ^ block) & 3u) == 0;
    // On a skipped sample all the light comes from the previous eye.
    // The other three samples each cover a third of that phase change.
    // Even at count 16, (15/16 + 1/3)*.04 < 1/16, so the extra
    // correction cannot make a sampled light's net weight negative.
    if (maxChange < .04 && (camera.flags & 2u) != 0 && (camera.flags & 12u) != 4u &&
        count >= 13 && grid[0].medium.x * grid[0].medium.w < 0.25 && !variableSun() && !any(grid[0].moving.xy != 0)) {
        if (rest) {
            scatter[id] = float4(clamp(accumulated,0,65504),min(count-1,12));
            return;
        }
        missed = 1.0/3.0;
    }
#endif
    PhaseShift phaseShift = {previous, g};
    float3 correction;
#ifdef COSMIC_RAY_QUERY
    SampleSequence rng = sequenceAt(id.xy, camera.phase, 11243 + id.z);
    float3 value = exposed(sampleVolume(world, wi, rng, phaseShift, correction));
#else
    float3 value = exposed(sampleVolume(world, wi, phaseShift, correction));
#endif
    // Exposure applies to signed radiance differences too.
    float history = 1 - rcp(count);
    value = lerp(value, accumulated, history);
    if (maxChange > 0) value += correction * (grid[0].photometry.z * (history+missed));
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
    float3 eye = fogOrigin(uv);
    float2 span = fogSpan(eye,dir);
    float d0 = span.x;
    integrated[uint3(id.xy,0)] = 0;
    float opacity = 0;
    // Store the integral at slice boundaries, including an explicit
    // transparent boundary at the eye. Integrate the constant source term
    // analytically over each interval, including height-dependent density.
    for (uint z = 0; z < fog.dimensions.z; ++z) {
        float d1 = radialDistance(float(z+1), span);
        float tau = thickness(eye.y + dir.y * d0, eye.y + dir.y * d1, d1-d0, grid[0].medium);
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
    float3 eye = fogOrigin(uv);
    float2 span = fogSpan(eye,ray);
    float distance = clamp(color.a * length(axis), span.x, span.y);
    float z = (radialCoordinate(distance, span) * fog.dimensions.z + 0.5) / (fog.dimensions.z + 1);
    float4 air = volume.SampleLevel(float3(uv, z), 0);
    // Correct the low-resolution footprint at the boundary, grazing rays and
    // disocclusions. Preserve the resolved mean source over the visible chord.
    float2 y = eye.y + ray.y * float2(span.x, distance);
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
