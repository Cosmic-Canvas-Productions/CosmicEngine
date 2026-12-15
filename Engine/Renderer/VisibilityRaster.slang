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
Hit visibilityVS(float3 position : POSITION, uint packet : SV_VulkanInstanceID) {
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

struct CutoutHit {
    float4 clip : SV_Position;
    nointerpolation uint packet;
    float2 uv;
};

[shader("vertex")]
CutoutHit cutoutVisibilityVS(float3 position : POSITION, float2 uv : TEXCOORD0,
                            uint packet : SV_VulkanInstanceID) {
    CutoutHit hit;
    float3 world = mul(instances[drawPackets[packet].y].world, float4(position,1)).xyz;
    hit.clip = mul(view.viewProjection,float4(world,1));
    hit.packet = packet;
    hit.uv = uv;
    return hit;
}

[shader("fragment")]
uint2 cutoutVisibilityPS(CutoutHit hit, uint triangle : SV_PrimitiveID) : SV_Target {
    if (!covered(materials[drawPackets[hit.packet].z],hit.uv)) discard;
    return uint2(hit.packet,triangle);
}
