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
    uint4 cameraPrimitives; // offset and length in drawPackets, used by primary paths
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
[[vk::binding(15, 2)]] Texture2D<float4> emissionImage;
#ifdef COSMIC_STANDARD_LAYERS
// Volumetrics binds its own grid in a separate set layout.
[[vk::binding(16, 2)]] Texture2D<uint4> reflectanceImage;
[[vk::binding(17, 2)]] Texture2D<uint4> clearcoatImage;
[[vk::binding(18, 2)]] Texture2D<uint4> opticalImage;

// Pack pairs through the standard 32-bit instruction set. Scalar
// f32tof16/f16tof32 can introduce optional 16-bit arithmetic features.
uint2 opticalPair(float4 value) {
    return uint2(packHalf2x16(value.xy),packHalf2x16(value.zw));
}
float4 opticalValue(uint2 bits) {
    return float4(unpackHalf2x16ToFloat(bits.x),unpackHalf2x16ToFloat(bits.y));
}
// Film IOR and thickness are unbounded positive floats. Retain their
// full exponent range and 15 fraction bits each, using the two low
// bytes for a single half-precision weight. Metal is filled in later.
uint2 packInterference(float4 film) {
    uint weight=packHalf2x16(float2(film.z,0));
    return (asuint(film.xy)&0xffffff00u)|uint2(weight&255u,weight>>8);
}
float4 unpackInterference(uint2 bits) {
    uint weight=(bits.x&255u)|((bits.y&255u)<<8);
    return float4(asfloat(bits&0xffffff00u),unpackHalf2x16ToFloat(weight).x,0);
}
float4 loadReflectance(int3 coord) {
    return opticalValue(reflectanceImage.Load(coord).xy);
}
#endif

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
    float4 emission : SV_Target4; // linear radiance and material ambient visibility
#ifdef COSMIC_OUTPUT_OPTICAL
    uint4 reflectance : SV_Target5; // reflectance, iridescence
    uint4 clearcoat : SV_Target6; // coating, sheen
    uint4 physical : SV_Target7; // diffuse transmission, tangent, anisotropy and retroreflection
#else
    uint2 reflectance : SV_Target5;
#ifdef COSMIC_OUTPUT_CLEARCOAT
    uint2 clearcoat : SV_Target6;
#endif
#endif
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
#ifdef COSMIC_STANDARD_LAYERS

// A unit tangent needs two coordinates. A 16-bit octahedral pair
// leaves two half scalars for the independent lobe weights without
// changing the eight render targets or reducing their sample count.
uint2 packLobes(SurfaceLayer layer) {
    uint2 direction=uint2(round(saturate(0.5+0.5*encodeNormal(layer.anisotropy.xyz))*65535.0));
    return uint2(direction.x|(direction.y<<16),
                 packHalf2x16(float2(layer.anisotropy.w,layer.retroreflection)));
}

// The coating and substrate may have independently textured normals
// and reflectance, even when a separate metallic map is also present.
SurfaceLayer loadInterface(int3 coord) {
    SurfaceLayer layer=(SurfaceLayer)0;
    if ((materialFeatures&8u)!=0) {
        float4 value=opticalValue(clearcoatImage.Load(coord).xy);
        layer.amount=value.z;
        if (layer.amount>0) {
            layer.normal=decodeNormal(value.xy);
            layer.rough=max(0.08,value.w);
        }
    }
    if ((materialLayoutFeatures & (60u<<23))!=0 || (additionalMaterialFeatures&512u)!=0) {
        layer.iridescence=unpackInterference(reflectanceImage.Load(coord).zw);
        layer.sheen=opticalValue(clearcoatImage.Load(coord).zw);
        uint4 sampled=opticalImage.Load(coord);
        layer.diffuseTransmission=opticalValue(sampled.xy);
        float2 weights=unpackHalf2x16ToFloat(sampled.w);
        float2 t=float2(sampled.z&65535u,sampled.z>>16)*(2.0/65535.0)-1;
        if (weights.x>0) layer.anisotropy=float4(decodeNormal(t),weights.x);
        layer.retroreflection=weights.y;
    }
    return layer;
}
#endif

float2 motionVector(float4 current, float4 previous) {
    if (camera.history == 0 || previous.w <= 1.0e-5 || current.w <= 1.0e-5) return 0;
    return clamp(0.5 * (previous.xy / previous.w - current.xy / current.w), -65504.0, 65504.0);
}

struct MeshVertex {
    float3 position;
    float3 normal;
    float4 uv;
};

MeshVertex loadVertex(uint index) {
    uint offset = index * 40;
    MeshVertex v;
    v.position = asfloat(vertexStream.Load3(offset));
    v.normal = asfloat(vertexStream.Load3(offset + 12));
    v.uv = asfloat(vertexStream.Load4(offset + 24));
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
    float4 tx, ty;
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
    float4 uv;
    Gradients grad;
    float3 previousWorld;
    float3 winding;
    float3 weights;
    float2 baryX,baryY;
};

// The visibility record holds the list mode in the top three bits and
// the number of primitives in the remaining bits. Point and line streams
// never fetch imaginary triangle indices.
uint primitiveCount(uint4 packet) { return packet.w & 0x1fffffffu; }
uint primitiveWidth(uint4 packet) {
    uint mode=packet.w>>29;
    return mode==0 ? 3u : (mode & 1u)!=0 ? 2u : 1u;
}
uint3 primitiveIndices(uint4 packet,uint ordinal) {
    uint width=primitiveWidth(packet);
    uint first=packet.x+width*ordinal;
    return uint3(indexStream[first],indexStream[first+min(1u,width-1)],indexStream[first+width-1]);
}

// Perspective weights at the orthogonal projection of a sample onto a
// segment in pixel space. Homogeneous differences keep clipped endpoints
// well defined, including an endpoint on the eye plane.
float segmentWeight(float4 a,float4 b,float2 ndc) {
    float2 u=(a.xy-ndc*a.w)/camera.texel;
    float2 v=(b.xy-ndc*b.w)/camera.texel;
    float2 axis=(b.xy*a.w-a.xy*b.w)/camera.texel;
    float denominator=dot(u-v,axis);
    return abs(denominator)>1e-20 ? saturate(dot(u,axis)/denominator) : 0;
}
TriangleSample strokeSample(float4 a,float4 b,float2 pixel,uint width) {
    TriangleSample s=(TriangleSample)0;
    s.weight=float3(1,0,0);
    if (width==1) return s;
    float2 ndc=pixel*camera.texel*2-1;
    float t=segmentWeight(a,b,ndc);
    s.weight=float3(1-t,t,0);
    float2 dir=1.0-2.0*float2(uint2(pixel)&1);
    float2 step=dir*camera.texel*2;
    s.dx.x=(segmentWeight(a,b,ndc+float2(step.x,0))-t)*dir.x;
    s.dy.x=(segmentWeight(a,b,ndc+float2(0,step.y))-t)*dir.y;
    return s;
}

// The caller selects the instance and the material program. Geometry fetch,
// interpolation and history use the same layout for every opaque material.
ResolvedVertex resolveVertex(uint4 packet, uint2 hit, InstanceData instance, float4x4 viewProjection, float2 pixel) {
    uint3 ids=primitiveIndices(packet,hit.y);
    uint ia=ids.x, ib=ids.y, ic=ids.z;
    MeshVertex a = loadVertex(ia);
    MeshVertex b = loadVertex(ib);
    MeshVertex c = loadVertex(ic);
    float3 pa = mul(instance.world, float4(a.position, 1)).xyz;
    float3 pb = mul(instance.world, float4(b.position, 1)).xyz;
    float3 pc = mul(instance.world, float4(c.position, 1)).xyz;
    float4 aClip=mul(viewProjection,float4(pa,1));
    float4 bClip=mul(viewProjection,float4(pb,1));
    TriangleSample s;
    if (primitiveWidth(packet)==3)
        s=triangleSample(aClip,bClip,mul(viewProjection,float4(pc,1)),pixel);
    else s=strokeSample(aClip,bClip,pixel,primitiveWidth(packet));
    float3 w = s.weight;
    float3 world = pa * w.x + pb * w.y + pc * w.z;
    // The same barycentric material point at the previous submission.
    float3 local = previousPosition(ia,a.position,instance.upper.w) * w.x +
                   previousPosition(ib,b.position,instance.upper.w) * w.y +
                   previousPosition(ic,c.position,instance.upper.w) * w.z;
    float3 na = instanceNormal(instance,a.normal);
    float3 nb = instanceNormal(instance,b.normal);
    float3 nc = instanceNormal(instance,c.normal);
    float3 normal = na*w.x + nb*w.y + nc*w.z;
    float4 uv = a.uv * w.x + b.uv * w.y + c.uv * w.z;
    Gradients grad;
    grad.dx = (pb - pa) * s.dx.x + (pc - pa) * s.dx.y;
    grad.dy = (pb - pa) * s.dy.x + (pc - pa) * s.dy.y;
    grad.tx = (b.uv - a.uv) * s.dx.x + (c.uv - a.uv) * s.dx.y;
    grad.ty = (b.uv - a.uv) * s.dy.x + (c.uv - a.uv) * s.dy.y;
    grad.nx = (nb - na) * s.dx.x + (nc - na) * s.dx.y;
    grad.ny = (nb - na) * s.dy.x + (nc - na) * s.dy.y;
    float3 previousWorld = mul(instance.previous,float4(local,1)).xyz;
    ResolvedVertex result = { world, normal, uv, grad, previousWorld, cross(pb-pa,pc-pa), w, s.dx, s.dy };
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
