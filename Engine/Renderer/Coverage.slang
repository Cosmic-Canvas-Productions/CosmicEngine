#pragma once
[[vk::binding(0, 0)]] Sampler2DArray<float4> paint;
// The ordinary path aliases paint. Block-compressed materials bind the
// original alpha plane of each pinned layer so silhouettes stay exact.
[[vk::binding(10, 0)]] Sampler2DArray<float4> opacityMap;
[[vk::binding(1, 1)]] StructuredBuffer<float4> materials;

// A deterministic base-level, bilinear opacity test in every visibility
// pass. Ray candidates have no screen derivatives. RGB can still use the
// anisotropic material footprint independently of geometric coverage.
bool covered(float4 material, float2 uv) {
    if (material.w <= 0) return true;
    return opacityMap.SampleLevel(float3(uv,material.x),0).a >= material.w;
}

#ifdef COSMIC_RAY_QUERY
#include "GeometryStreams.slang"

bool coveredHit(uint draw, uint triangle, float2 barycentric) {
    uint4 packet = drawPackets[draw];
    float4 material = materials[packet.z];
    if (material.w <= 0) return true;
    uint start = packet.x + 3*triangle;
    float2 a = asfloat(vertexStream.Load2(40*indexStream[start]+24));
    float2 b = asfloat(vertexStream.Load2(40*indexStream[start+1]+24));
    float2 c = asfloat(vertexStream.Load2(40*indexStream[start+2]+24));
    return covered(material,a + (b-a)*barycentric.x + (c-a)*barycentric.y);
}
#endif
