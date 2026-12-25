#pragma once

// Solar visibility stays separate so even a coarse probe can preserve a
// sharp forward lobe. The remaining light carries its RGB integral and first
// directional moment, packed into 16 bytes per world-space cell.
#ifdef COSMIC_MEDIUM_UPDATE
[[vk::binding(22,3)]] RWStructuredBuffer<uint4> probeData;
#else
[[vk::binding(22,3)]] StructuredBuffer<uint4> probeData;
#endif

uint probeIndex(uint3 cell, uint n) { return cell.x + n * (cell.y + n * cell.z); }
// Signed E6M9. Keep an extra exponent bit for daylight, and use only
// core 32-bit instructions on devices without native FP16 arithmetic.
float4 probeDecode(uint2 pair) {
    uint4 h = uint4(pair, pair >> 16) & 0xffffu;
    uint4 code = h & 0x7fffu;
    uint4 bits = ((code << 14) + 0x30000000u) | ((h & 0x8000u) << 16);
    return select(code == 0u, float4(0), asfloat(bits));
}
uint2 probeEncode(float4 value) {
    uint4 bits = asuint(value);
    uint4 code = clamp((bits & 0x7fffffffu) + 0x2000u, 0x30000000u, 0x4fffc000u);
    uint4 h = ((code - 0x30000000u) >> 14) | ((bits >> 16) & 0x8000u);
    return h.xy | (h.zw << 16);
}

#ifdef COSMIC_MEDIUM_UPDATE
struct ProbeUpdate { uint dimension, stride, iteration, moving; };
[[vk::push_constant]] ConstantBuffer<ProbeUpdate> update;

[shader("compute")]
[numthreads(4,4,4)]
void mediumUpdateCS(uint3 id : SV_DispatchThreadID) {
    uint n = update.dimension, frame = update.iteration;
    uint3 shift = uint3(frame, frame >> 1, frame >> 2) & 1;
    uint3 cell = id * update.stride + (update.stride == 2 ? shift : uint3(0));
    uint index = probeIndex(cell, n);
    float3 center = 2 * ((float3(cell) + 0.5) / n) - 1;
    // Leave the border cells alive for interpolation across the sphere.
    float limit = 1 + 3.5 / n;
    if (dot(center,center) > limit*limit) return;
    uint sampleIndex = frame < 8 ? frame : 8 + (frame-8)/8;
    if (update.moving != 0) sampleIndex = frame;
    SampleSequence rng = sequenceAt(uint2(index, 3187), sampleIndex, update.moving != 0 ? 4513 : 82817);
    float3 pos = center + (float3(nextPair(rng), nextPair(rng).x) * 2 - 1) / n;
    float3 p = grid[0].fogCenter.xyz + pos * grid[0].medium.w;
    float3 l = capDirection(solarAxis(), sourceCap(), nextPair(rng));
    float sun = 0;
    if (grid[0].photometry.x > 0) sun = beamVisibility(p,l,rayReach())*pathBeam(p,l,rayReach());

    float3 wi = samplePhase(float3(0,1,0), 0, nextPair(rng));
    RadiancePath path = followPanes(p,wi,rng);
    RayContact hit = path.hit;
    float3 bounced = pathEmission(path);
    if (!hit.valid()) bounced = pathEnvironment(path);
    else {
        uint address = findCard(hit,path.origin+path.direction*hit.t,path.direction);
        if (address != invalidCard) {
            SurfaceSample receiver = surfaceSamples[address];
            bounced = directLighting(receiver,address) + cacheSolarReflection(receiver,path.direction);
            if (frame > 0) bounced += outgoing[address].rgb;
        }
    }
    bounced = pathResult(path,bounced,rng);
    float3 moment;
    float3 local = volumeLamps(p, wi, 0, hash32(rng.stream ^ sampleIndex), moment);
    moment += dot(bounced,float3(0.2126,0.7152,0.0722))*wi;
    float4 color = float4(bounced + local, sun);
    float4 axis = float4(moment, 1);
    // Each invocation owns one address. No neighbor reads are allowed in
    // this pass. The entire field is reinitialized after a scene revision.
    if (frame > 0) {
        uint4 prior = probeData[index];
        float4 old = probeDecode(prior.zw);
        float count = min(old.w + 1, update.moving != 0 ? 4 : 48);
        color = lerp(probeDecode(prior.xy), color, 1/count);
        axis = float4(lerp(old.xyz, moment, 1/count), count);
    }
    probeData[index] = uint4(probeEncode(color), probeEncode(axis));
}
#else
float3 probeValue(float3 p, float3 direction, float3 jitter) {
    uint n = camera.raySamples == 4 ? 128 : camera.raySamples == 2 ? 96 : 64;
    float3 normalized = (p - grid[0].fogCenter.xyz) / grid[0].medium.w;
    // A stochastic trilinear lookup uses one memory transaction per bounce.
    float3 index = (0.5 + 0.5 * normalized) * n - 0.5 + jitter;
    uint3 cell = uint3(clamp(index, 0, float(n-1)));
    uint4 packed = probeData[probeIndex(cell, n)];
    float4 ambient = probeDecode(packed.xy);
    float3 moment = probeDecode(packed.zw).xyz;
    float intensity = dot(ambient.rgb, float3(0.2126,0.7152,0.0722));
    float lengthM = max(length(moment), 1e-8);
    float g = grid[0].scatter.w;
    // An HG distribution has first moment g. Its spherical convolution
    // with another HG multiplies their two mean cosines.
    float width = g * saturate(lengthM / max(intensity,1e-7));
    float phase = hgPhase(dot(direction, moment) / lengthM, width);
    float3 value = ambient.rgb * (4*pi*phase);
    float lux = grid[0].photometry.x * weatherTransmission(p) * ambient.w * 2 / (2 - sourceCap());
    value += solarTint() * (lux * hgPhase(dot(direction, solarAxis()), g));
    return grid[0].scatter.rgb * value;
}
#endif

#if !defined(COSMIC_MEDIUM_UPDATE) && defined(COSMIC_RAY_QUERY)
// Invert integrated optical depth along a bounded ray. Work from the lower
// endpoint so that the exponential part can only decay. This handles both
// directions and the kink at the base without iterative root finding.
float opticalPosition(float2 heights, float length, float4 medium, float tau, float target) {
    float a = min(heights.x, heights.y) - medium.y;
    float b = max(heights.x, heights.y) - medium.y;
    bool reverse = heights.x > heights.y;
    float below = b <= 0 ? 1 : saturate(-a / max(b-a, 1e-8));
    float flat = below * length * medium.x;
    float optical = reverse ? tau-target : target;
    float fraction;
    if (optical < flat || below >= 1) {
        fraction = below * (optical / max(flat, 1e-10));
    } else {
        float t = saturate((optical - flat) / max(tau - flat, 1e-10));
        float k = medium.z * max(0, b - max(a, 0));
        float u = k < 0.002 ? t * (1 - 0.5*k*(1-t)) : -log(max(1e-30, 1 - t * (1 - exp(-k)))) / k;
        fraction = lerp(below, 1.0, saturate(u));
    }
    return length * (reverse ? 1 - fraction : fraction);
}

// Integrate incident radiance on the segment from a reflecting surface to
// a sampled emitter, the sky, or another surface. One conditional collision
// is enough to estimate single scattering without discarding the endpoint.
float3 transportSegment(float3 p, float3 direction, float maximum, float3 endpoint,
                        inout SampleSequence rng) {
    float4 medium = grid[0].medium;
    if (medium.x <= 0) return endpoint;
    float2 span = volumeInterval(p, direction, maximum, grid[0].fogCenter.xyz, medium.w);
    float s = span.y - span.x;
    float2 y = p.y + span * direction.y;
    float tau = thickness(y.x, y.y, s, medium);
    float tr = exp(-tau);
    if (tau < 1e-6 || !any(grid[0].scatter.rgb > 0)) return tr * endpoint;
    float opacity = tau < 0.002 ? tau * (1 - 0.5*tau) : 1 - tr;
    float2 u = nextPair(rng);
    float target = -log(max(1e-18, 1 - u.x * opacity));
    float t = span.x + opticalPosition(y, s, medium, tau, target);
    float3 source = probeValue(p + direction * t, direction, float3(nextPair(rng),u.y));
    return tr * endpoint + opacity * source;
}
#endif
