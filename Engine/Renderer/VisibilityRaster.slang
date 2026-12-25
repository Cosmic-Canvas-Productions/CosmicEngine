#include "InstanceData.slang"
[[vk::binding(0, 1)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(0, 2)]] StructuredBuffer<uint4> drawPackets;
struct ViewData { float4x4 viewProjection; };
[[vk::push_constant]] ConstantBuffer<ViewData> view;

struct Hit {
    float4 clip : SV_Position;
    nointerpolation uint packet;
};

[shader("vertex")]
Hit visibilityVS(float3 position : POSITION, uint packet : SV_VulkanInstanceID,
                 out float pointSize : SV_PointSize) {
    pointSize=1;
    Hit hit;
    float3 world = mul(instances[drawPackets[packet].y].world, float4(position, 1)).xyz;
    hit.clip = mul(view.viewProjection, float4(world, 1));
    hit.packet = packet;
    return hit;
}

[shader("fragment")]
uint2 visibilityPS(Hit hit, uint triangle : SV_PrimitiveID) : SV_Target {
    return uint2(hit.packet, triangle);
}

#include "Coverage.slang"

[shader("vertex")]
Hit pulledVisibilityVS(uint packet : SV_VulkanInstanceID,uint corner : SV_VulkanVertexID,
                       out float pointSize : SV_PointSize) {
    pointSize=1;
    uint index=rasterIndices[corner];
    float3 position=asfloat(rasterVertices.Load3(40u*index));
    float3 world=mul(instances[drawPackets[packet].y].world,float4(position,1)).xyz;
    Hit hit={mul(view.viewProjection,float4(world,1)),packet};
    return hit;
}

struct CutoutHit {
    float4 clip : SV_Position;
    nointerpolation uint packet;
    float4 uv;
    float alpha;
    RasterUV additional;
};

[shader("vertex")]
CutoutHit cutoutVisibilityVS(float3 position : POSITION, float4 uv : TEXCOORD0,
                            uint packet : SV_VulkanInstanceID, uint index : SV_VulkanVertexID,
                             out float pointSize : SV_PointSize) {
    pointSize=1;
    CutoutHit hit;
    float3 world = mul(instances[drawPackets[packet].y].world, float4(position,1)).xyz;
    hit.clip = mul(view.viewProjection,float4(world,1));
    hit.packet = packet;
    hit.uv = uv;
    hit.alpha = vertexTint(index).a;
    hit.additional=directUVs(index,drawPackets[packet].z);
    return hit;
}

[shader("vertex")]
CutoutHit pulledCutoutVisibilityVS(uint packet : SV_VulkanInstanceID,uint corner : SV_VulkanVertexID,
                                  out float pointSize : SV_PointSize) {
    pointSize=1;
    RasterVertex v=pullVertex(corner);
    float3 world=mul(instances[drawPackets[packet].y].world,float4(v.position,1)).xyz;
    CutoutHit hit={mul(view.viewProjection,float4(world,1)),packet,v.uv,vertexTint(v.index).a,v.additional};
    return hit;
}

[shader("fragment")]
uint2 cutoutVisibilityPS(CutoutHit hit, uint triangle : SV_PrimitiveID, bool front : SV_IsFrontFace) : SV_Target {
    uint4 packet = drawPackets[hit.packet];
    if (((packet.w>>29)==0 && !visibleFace(packet.z,front,instances[packet.y])) ||
        !coveredRaster(materials[packet.z],hit.uv,packet.z,hit.alpha,rasterInputs(hit.additional,0,packet.z))) discard;
    return uint2(hit.packet,triangle);
}
