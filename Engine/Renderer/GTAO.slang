#include "Deferred.slang"

struct AmbientParameters {
    float4x4 worldToView;
    float2 tanHalfFov;
    float radius;
    uint phase;
    uint2 extent;
    uint maxLevel, orthographic;
    float2 clip;
};
[[vk::push_constant]] ConstantBuffer<AmbientParameters> ao;
[[vk::binding(11, 2)]] Texture2D<float2> pyramid;
[[vk::binding(12, 2)]] Texture2D<float2> rawAO;
[[vk::binding(13, 2)]] Texture2D<float2> spatialAO;
[[vk::binding(14, 2)]] Texture2D<float4> previousAO;

static const float pi = 3.14159265359;

// Visit neighboring pixels in Hilbert order before assigning a pair of
// low-discrepancy samples. A direct linear screen-space ramp creates stripes
// when a wall runs nearly parallel to one of the sampling directions.
float2 samplePhase(uint2 p) {
    p &= 63u;
    uint index = 0;
    [unroll] for (int bit = 5; bit >= 0; --bit) {
        uint2 quadrant = (p >> bit) & 1u;
        index = 4 * index + ((3 * quadrant.x) ^ quadrant.y);
        if (quadrant.y == 0) p = quadrant.x != 0 ? 63u - p.yx : p.yx;
    }
    return frac((float(index) + 0.5) * float2(0.75487766, 0.56984029) +
                float(ao.phase) * float2(0.618034, 0.414214));
}

float3 viewPosition(float2 uv, float z) {
    return float3((2*uv-1)*ao.tanHalfFov*(ao.orthographic != 0 ? 1 : z),-z);
}

float3 worldNormal(int2 p) {
    return decodeNormal(normalImage.Load(int3(p, 0)).xy);
}

float3 viewNormal(float3 n) {
    return mul(ao.worldToView, float4(n, 0)).xyz;
}

bool insideImage(int2 p) {
    return all(p >= 0) && all(p < int2(ao.extent));
}

// Filtered surface GI uses occlusion to guide reconstruction. Retain
// the full horizon estimate on cuts, during warmup, and when used
// directly by the material.
bool guidingContacts() {
    return (camera.flags & 3u) == 3u && camera.phase >= 12 && camera.history != 0;
}

// Integrate cos(theta - normalAngle) * sin(theta) from the eye direction
// to one horizon. Components are the unnormalized slice projection of N.
float arc(float horizonCos, float front, float lateral) {
    float c = clamp(horizonCos, -1.0, 1.0);
    float s = sqrt(saturate(1 - c * c));
    return 0.5 * (front * s * s + lateral * (acos(c) - c * s));
}

float sampleHorizon(float2 center, float2 direction, float distancePx, float3 origin, float3 v, float limit) {
    float2 uv = (center + direction * distancePx) * camera.texel;
    if (any(uv < 0) || any(uv >= 1)) return limit;
    uint level = min(min(ao.maxLevel, 4u), uint(max(0.0, log2(distancePx) - 2.5)));
    uint2 size = max(ao.extent >> level, uint2(1));
    uint2 q = min(uint2(uv * float2(size)), size - 1);
    float z = pyramid.Load(int3(q, level)).y;
    if (z <= 0) return limit;
    float3 offset = viewPosition((float2(q) + 0.5) / float2(size), z) - origin;
    float d = length(offset);
    float falloff = 1 - smoothstep(0.55 * ao.radius, ao.radius, d);
    float cosAngle = dot(offset, v) / max(d, 1.0e-6);
    return lerp(limit, cosAngle, falloff);
}

float confidence(int2 p, float z, float3 normal, float footprint) {
    float sum = 0;
    const int2 steps[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 q = p + steps[i];
        if (!insideImage(q)) continue;
        float other = pyramid.Load(int3(q, 0)).y;
        float similarity = smoothstep(0.45, 0.95, dot(normal, worldNormal(q)));
        sum += similarity * (1 - smoothstep(footprint, 5 * footprint, abs(z - other)));
    }
    return 0.25 * sum;
}

[shader("fragment")]
float2 gtaoPS(float4 position : SV_Position) : SV_Target {
    int2 p = int2(position.xy);
    float z = pyramid.Load(int3(p, 0)).y;
    if (camera.debug == 10) {
        uint level = min(ao.maxLevel, 5u);
        uint2 size = max(ao.extent >> level, uint2(1));
        uint2 q = min(uint2(position.xy * camera.texel * float2(size)), size - 1);
        float depth = pyramid.Load(int3(q, level)).x;
        float farZ = rcp(camera.inverseViewProjection[3][2] * depth + camera.inverseViewProjection[3][3]);
        if (ao.orthographic != 0) farZ = lerp(ao.clip.y,ao.clip.x,depth);
        return float2(log2(1 + farZ) / log2(1 + ao.clip.y), 1);
    }
    if (z <= 0) return float2(1, 0);
    float3 point = viewPosition(position.xy * camera.texel, z);
    float3 v = ao.orthographic != 0 ? float3(0,0,1) : normalize(-point);
    float3 n = worldNormal(p);
    float footprint = -2.0 * (ao.orthographic != 0 ? 1 : z) * ao.tanHalfFov.y * camera.texel.y;
    float edge = confidence(p, z, n, footprint);
    float radiusPx = ao.radius / footprint;
    if (radiusPx <= 1) return float2(1, edge);

    // Rotate a uniform set of half-circles about the local view ray, then
    // project each search direction onto the screen. This keeps slices
    // uniformly spaced even near the sides of a wide field of view.
    n = viewNormal(n);
    float front = max(dot(v, n), 0.0);
    float inv = 1.0 / (1.0 + v.z);
    float3 basisX = float3(1 - v.x * v.x * inv, -v.x * v.y * inv, -v.x);
    float3 basisY = float3(-v.x * v.y * inv, 1 - v.y * v.y * inv, -v.y);
    float2 noise = samplePhase(uint2(p));
    float3 origin = point + v * (0.025 * footprint);
    float integral = 0, open = 0;
    bool guide = guidingContacts();
    int slices = guide ? 2 : 3;
    [unroll] for (int i = 0; i < 3; ++i) {
        if (i >= slices) break;
        float angle = (float(i) + noise.x) * (pi / float(slices));
        float3 t = cos(angle) * basisX + sin(angle) * basisY;
        float2 axis = (t.xy - v.xy * (t.z / v.z)) * float2(1, -1);
        float lateral = dot(t, n);
        float projection = sqrt(front * front + lateral * lateral);
        float limit = clamp(-lateral / max(projection, 1e-6), -1.0, 1.0);
        float plus = limit, minus = -limit;
        [unroll] for (int j = 0; j < 3; ++j) {
            float u = (float(j) + frac(noise.y + float(i) * 0.381966)) / 3;
            float offset = 1.25 + u * u * (max(radiusPx, 1.25) - 1.25);
            plus = max(plus, sampleHorizon(position.xy, axis, offset, origin, v, limit));
            minus = max(minus, sampleHorizon(position.xy, -axis, offset, origin, v, -limit));
        }
        integral += arc(plus, front, lateral) + arc(minus, front, -lateral);
        open += arc(limit, front, lateral) + arc(-limit, front, -lateral);
    }
    // Normalize by the unobstructed quadrature to keep open planes neutral.
    return float2(saturate(integral / max(open, 1.0e-6)), edge);
}

[shader("fragment")]
float2 gtaoSpatialPS(float4 position : SV_Position) : SV_Target {
    int2 p = int2(position.xy);
    float2 center = rawAO.Load(int3(p, 0));
    if (camera.debug == 8 || camera.debug == 10) return center;
    if (camera.debug == 9) return center.yy;
    float z = pyramid.Load(int3(p, 0)).y;
    if (z <= 0) return center;
    float3 normal = worldNormal(p);
    float3 n = viewNormal(normal);
    float footprint = -2.0 * (ao.orthographic != 0 ? 1 : z) * ao.tanHalfFov.y * camera.texel.y;
    // A neighbor lies along the center ray plus the angular offset of
    // this tap. Project both onto the plane once. Normal agreement is
    // invariant under the camera rotation, so keep it in world space.
    float3 ray = ao.orthographic != 0 ? float3(0,0,-1) : viewPosition(position.xy * camera.texel, 1);
    float2 step = (2 * ao.tanHalfFov * camera.texel) * n.xy / footprint;
    float slope = dot(ray,n) / footprint;
    float sum = center.x, weight = 1;
    int radius = guidingContacts() ? 1 : 2;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int2 q = p + int2(x, y);
            if ((x == 0 && y == 0) || !insideImage(q)) continue;
            float depth = pyramid.Load(int3(q, 0)).y;
            if (depth <= 0 || abs(depth - z) > 8 * footprint) continue;
            float plane = (depth - z) * slope + (ao.orthographic != 0 ? 1 : depth) * dot(step,float2(x,y));
            float agreement = saturate(dot(normal, worldNormal(q)));
            float2 sampleAO = rawAO.Load(int3(q, 0));
            float w = exp2(-0.45 * float(x*x + y*y) - 3 * plane * plane);
            w *= agreement * agreement * agreement * agreement * lerp(0.2, 1.0, min(center.y, sampleAO.y));
            sum += w * sampleAO.x;
            weight += w;
        }
    }
    return float2(sum / weight, center.y);
}

[shader("fragment")]
float4 gtaoTemporalPS(float4 position : SV_Position) : SV_Target {
    int2 p = int2(position.xy);
    float2 current = spatialAO.Load(int3(p, 0));
    float depth = sceneDepth.Load(int3(p, 0));
    if (depth <= 0) return float4(camera.debug == 11 ? 0 : 1, 0, 0, 0);
    float2 uv = position.xy * camera.texel;
    float4 world = mul(camera.inverseViewProjection, float4(uv * 2 - 1, depth, 1));
    float2 oct = normalImage.Load(int3(p, 0)).xy;
    float4 result = float4(current.x, ao.orthographic != 0 ? lerp(ao.clip.y,ao.clip.x,depth) : rcp(world.w), oct);
    bool inspect = camera.debug == 11;
    if (inspect) result.x = 0;
    if (camera.history == 0) return result;

    float4 motion = velocityImage.Load(int3(p,0));
    float2 previousUV = uv + motion.xy;
    // The occluding neighborhood evolves even when the reprojected surface
    // itself matches. Forget it after travel beyond the local AO support.
    float expected = motion.z;
    if (expected <= 0 || any(previousUV < 0) || any(previousUV >= 1)) return result;
    float3 normal = decodeNormal(oct);
    float2 samplePos = previousUV / camera.texel - 0.5;
    int2 base = int2(floor(samplePos));
    float2 fraction = frac(samplePos);
    float weight = 0, history = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 offset = int2(i & 1, i >> 1);
        int2 q = base + offset;
        if (!insideImage(q)) continue;
        float4 old = previousAO.Load(int3(q, 0));
        if (old.y <= 0 || abs(old.y - expected) > max(0.008, expected * 0.004)) continue;
        float2 factors = select(offset != 0, fraction, 1 - fraction);
        float w = factors.x * factors.y * smoothstep(0.80, 0.97, dot(normal, decodeNormal(old.zw)));
        weight += w;
        history += w * old.x;
    }
    if (weight < 0.05) return result;
    float lo = current.x, hi = current.x;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 q = p + int2(x, y);
            if (!insideImage(q)) continue;
            float value = spatialAO.Load(int3(q, 0)).x;
            lo = min(lo, value);
            hi = max(hi, value);
        }
    }
    float blend = 0.85 * weight * lerp(0.45, 1.0, current.y) * exp2(-max(0,motion.w) * 5 / ao.radius);
    result.x = inspect ? blend : lerp(current.x, clamp(history / weight, lo - 0.015, hi + 0.015), blend);
    return result;
}
