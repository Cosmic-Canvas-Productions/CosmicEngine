#pragma once
// Current geometry shared by raster resolve, software traversal and ray hit shading.
[[vk::binding(0, 2)]] StructuredBuffer<uint4> drawPackets;
[[vk::binding(1, 2)]] ByteAddressBuffer vertexStream;
[[vk::binding(2, 2)]] StructuredBuffer<uint> indexStream;

float3 vertexPosition(uint index) {
    return asfloat(vertexStream.Load3(40u * index));
}
