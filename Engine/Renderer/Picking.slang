#include "Coverage.slang"
#include "InstanceData.slang"

[[vk::binding(0,1)]] StructuredBuffer<InstanceData> instances;

struct PickConstants {
    float4x4 projection;
    uint primitiveIndex;
    uint materialIndex;
    uint flags;
};
[[vk::push_constant]] ConstantBuffer<PickConstants> pick;

struct Selection {
    float4 clip : SV_Position;
    float2 uv;
    float depth;
    nointerpolation uint2 identity;
};

[shader("vertex")]
Selection pickVS(float3 position : POSITION, float2 uv : TEXCOORD0, uint slot : SV_VulkanInstanceID) {
    InstanceData instance = instances[slot];
    Selection value;
    value.clip = mul(pick.projection,mul(instance.world,float4(position,1)));
    // Parallel rays have unit clip W. Return the linear reverse Z sample.
    value.depth = (pick.flags & 2u) != 0 ? value.clip.z : value.clip.w;
    value.uv = uv;
    value.identity = instance.identity.xy;
    return value;
}

[shader("fragment")]
uint4 pickPS(Selection value) : SV_Target {
    if ((pick.flags & 1u) != 0 && !covered(materials[pick.materialIndex],value.uv)) discard;
    return uint4(value.identity,pick.primitiveIndex,asuint(value.depth));
}
