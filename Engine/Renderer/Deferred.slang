#pragma once
#include "InstanceData.slang"

// Set 2 is private to the deferred path. The packet number is the original
// draw index before frustum culling, never a compacted indirect command index.
struct DeferredCamera {
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float2 texel;
    uint history;
    uint debug;
    uint ambientEnabled;
    uint cacheIteration;
    uint pointCount;
    uint phase;
    float4 gainAndEye;
    uint raySamples;
    // 1 temporal jitter, 2 adaptive sampling, 4 stable view and lighting,
    // 8 scene motion, 16 material ages, 32 adaptive cuts, 64 camera motion.
    uint flags;
    float shutterFraction;
    float renderScale;
    // First dynamic vertex, envelope count, bind base, history layout
    // (0 unchanged, 1 separate, 2 interleaved, 3/4 planar at rest/in motion).
    uint4 pose;
};
#include "GeometryStreams.slang"
[[vk::binding(3, 2)]] ConstantBuffer<DeferredCamera> camera;
[[vk::binding(4, 2)]] Texture2D<uint2> visibilityIds;
[[vk::binding(5, 2)]] Texture2D<float> sceneDepth;
[[vk::binding(6, 2)]] Texture2D<float4> baseImage;
[[vk::binding(7, 2)]] Texture2D<float4> normalImage;
[[vk::binding(8, 2)]] Texture2D<float4> surfaceImage;
[[vk::binding(9, 2)]] Texture2D<float4> velocityImage;
[[vk::binding(10, 2)]] Texture2D<float4> ambientImage;

static const uint sunReferenceView = 48u;

// Compare unjittered projections. Light, cloud and exposure changes can
// reset lighting accumulation without moving the projected material.
bool movingCamera() { return (camera.flags & 64u) != 0; }

// The upper half of flags stores the angular step in solar radii (UNORM16).
float solarTravel() { return float(camera.flags >> 16) / 65535.0; }

struct GBuffer {
    float4 base : SV_Target0;
    float4 normal : SV_Target1; // octahedral shading and geometric normals
    float4 surface : SV_Target2;
    float4 velocity : SV_Target3; // UV displacement, previous distance, world travel in meters (negative for a stationary material age)
};

float2 foldOct(float2 p) {
    return (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0), float2(-1.0));
}

float2 encodeNormal(float3 n) {
    float2 p = n.xy / max(dot(abs(n), float3(1)), 1.0e-20);
    return n.z < 0 ? foldOct(p) : p;
}

float3 decodeNormal(float2 p) {
    float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
    if (n.z < 0) n.xy = foldOct(n.xy);
    return normalize(n);
}

float2 motionVector(float4 current, float4 previous) {
    if (camera.history == 0 || previous.w <= 1.0e-5 || current.w <= 1.0e-5) return 0;
    return clamp(0.5 * (previous.xy / previous.w - current.xy / current.w), -65504.0, 65504.0);
}

struct MeshVertex {
    float3 position;
    float3 normal;
    float2 uv;
};

MeshVertex loadVertex(uint index) {
    uint offset = index * 40;
    MeshVertex v;
    v.position = asfloat(vertexStream.Load3(offset));
    v.normal = asfloat(vertexStream.Load3(offset + 12));
    v.uv = asfloat(vertexStream.Load2(offset + 24));
    return v;
}

uint bindIndex(uint index) {
    return camera.pose.z + (index - camera.pose.x);
}

// Plane offsets use the envelope origin, not mesh-local indices.
// Three tightly packed float3 arrays follow the live vertices.
float3 posePosition(uint index, uint plane) {
    uint slot = index - camera.pose.x + plane * camera.pose.y;
    return asfloat(vertexStream.Load3(40u * camera.pose.z + 12u * slot));
}

float3 bindPosition(uint index) {
    if (camera.pose.w >= 3) return posePosition(index,0);
    return vertexPosition(bindIndex(index));
}

float3 previousPosition(uint index, float3 current, float samePose = 0) {
    if (samePose == 0 && camera.pose.w != 0 && index - camera.pose.x < camera.pose.y) {
        if (camera.pose.w == 4) return posePosition(index,2);
        if (camera.pose.w == 3) return current;
        if (camera.pose.w == 2)
            return asfloat(vertexStream.Load3(40u * bindIndex(index) + 24u));
        return vertexPosition(bindIndex(index) + camera.pose.y);
    }
    return current;
}

float cross2(float2 a, float2 b) { return a.x * b.y - a.y * b.x; }

// Solve sum(weight_i * (clip_i.xy - ndc * clip_i.w)) = 0. This gives
// perspective-correct weights without dividing by the w of a clipped vertex.
float3 triangleWeights(float4 a, float4 b, float4 c, float2 ndc, float3 fallback) {
    float2 x = a.xy - ndc * a.w;
    float2 y = b.xy - ndc * b.w;
    float2 z = c.xy - ndc * c.w;
    float3 area = float3(cross2(y, z), cross2(z, x), cross2(x, y));
    float sum = area.x + area.y + area.z;
    return abs(sum) > 1.0e-20 ? area / sum : fallback;
}

struct Gradients {
    float3 dx, dy;
    float2 tx, ty;
    float3 nx, ny;
};

struct TriangleSample {
    float3 weight;
    float2 dx, dy;
};

TriangleSample triangleSample(float4 a, float4 b, float4 c, float2 pixel) {
    float2 ndc = pixel * camera.texel * 2 - 1;
    TriangleSample s;
    s.weight = triangleWeights(a, b, c, ndc, float3(1, 0, 0));
    // Evaluate the helper lanes of the pixel's 2x2 quad on this same
    // triangle. Adjacent pixels can be background or a different material.
    float2 dir = 1.0 - 2.0 * float2(uint2(pixel) & 1);
    float2 step = dir * camera.texel * 2;
    float3 x = triangleWeights(a, b, c, ndc + float2(step.x, 0), s.weight);
    float3 y = triangleWeights(a, b, c, ndc + float2(0, step.y), s.weight);
    s.dx = (x.yz - s.weight.yz) * dir.x;
    s.dy = (y.yz - s.weight.yz) * dir.y;
    return s;
}

struct ResolvedVertex {
    float3 world, normal;
    float2 uv;
    Gradients grad;
    float3 previousWorld;
    float3 winding;
};

// The caller selects the instance and the material program. Geometry fetch,
// interpolation and history use the same layout for every opaque material.
ResolvedVertex resolveVertex(uint4 packet, uint2 hit, InstanceData instance, float4x4 viewProjection, float2 pixel) {
    uint first = packet.x + 3 * hit.y;
    uint ia = indexStream[first], ib = indexStream[first + 1], ic = indexStream[first + 2];
    MeshVertex a = loadVertex(ia);
    MeshVertex b = loadVertex(ib);
    MeshVertex c = loadVertex(ic);
    float3 pa = mul(instance.world, float4(a.position, 1)).xyz;
    float3 pb = mul(instance.world, float4(b.position, 1)).xyz;
    float3 pc = mul(instance.world, float4(c.position, 1)).xyz;
    TriangleSample s = triangleSample(mul(viewProjection, float4(pa, 1)),
                                      mul(viewProjection, float4(pb, 1)),
                                      mul(viewProjection, float4(pc, 1)), pixel);
    float3 w = s.weight;
    float3 world = pa * w.x + pb * w.y + pc * w.z;
    // The same barycentric material point at the previous submission.
    float3 local = previousPosition(ia,a.position,instance.upper.w) * w.x +
                   previousPosition(ib,b.position,instance.upper.w) * w.y +
                   previousPosition(ic,c.position,instance.upper.w) * w.z;
    float3 na = normalize(mul(instance.normal, float4(a.normal, 0)).xyz);
    float3 nb = normalize(mul(instance.normal, float4(b.normal, 0)).xyz);
    float3 nc = normalize(mul(instance.normal, float4(c.normal, 0)).xyz);
    float3 normal = na*w.x + nb*w.y + nc*w.z;
    float2 uv = a.uv * w.x + b.uv * w.y + c.uv * w.z;
    Gradients grad;
    grad.dx = (pb - pa) * s.dx.x + (pc - pa) * s.dx.y;
    grad.dy = (pb - pa) * s.dy.x + (pc - pa) * s.dy.y;
    grad.tx = (b.uv - a.uv) * s.dx.x + (c.uv - a.uv) * s.dx.y;
    grad.ty = (b.uv - a.uv) * s.dy.x + (c.uv - a.uv) * s.dy.y;
    grad.nx = (nb - na) * s.dx.x + (nc - na) * s.dx.y;
    grad.ny = (nb - na) * s.dy.x + (nc - na) * s.dy.y;
    float3 previousWorld = mul(instance.previous,float4(local,1)).xyz;
    ResolvedVertex result = { world, normal, uv, grad, previousWorld, cross(pb-pa,pc-pa) };
    return result;
}

float3 triangleColor(uint2 hit) {
    // Avalanche the packet and local triangle numbers for the debug view.
    uint n = (hit.x + 1) * 0x9e3779b9u ^ hit.y;
    n = (n ^ (n >> 16)) * 0x7feb352du;
    n = (n ^ (n >> 15)) * 0x846ca68bu;
    n ^= n >> 16;
    float3 color = float3(uint3(n, n >> 8, n >> 16) & 255u) / 255.0;
    return color * color;
}
