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
    float4 uv;
    float depth;
    float alpha;
    RasterUV additional;
    nointerpolation uint2 identity;
};

[shader("vertex")]
Selection pickVS(float3 position : POSITION, float4 uv : TEXCOORD0, uint slot : SV_VulkanInstanceID,
                 uint index : SV_VulkanVertexID, out float pointSize : SV_PointSize) {
    pointSize=1;
    InstanceData instance = instances[slot];
    Selection value;
    value.clip = mul(pick.projection,mul(instance.world,float4(position,1)));
    // Parallel rays have unit clip W. Return the linear reverse Z sample.
    value.depth = (pick.flags & 2u) != 0 ? value.clip.z : value.clip.w;
    value.uv = uv;
    value.alpha = vertexTint(index).a;
    value.additional=directUVs(index,pick.materialIndex);
    value.identity = instance.identity.xy;
    return value;
}

[shader("vertex")]
Selection pulledPickVS(uint slot : SV_VulkanInstanceID,uint corner : SV_VulkanVertexID,
                       out float pointSize : SV_PointSize) {
    pointSize=1;
    InstanceData instance=instances[slot];
    RasterVertex v=pullVertex(corner);
    Selection value;
    value.clip=mul(pick.projection,mul(instance.world,float4(v.position,1)));
    value.depth=(pick.flags&2u)!=0 ? value.clip.z : value.clip.w;
    value.uv=v.uv;
    value.alpha=vertexTint(v.index).a;
    value.additional=v.additional;
    value.identity=instance.identity.xy;
    return value;
}

[shader("fragment")]
uint4 pickPS(Selection value, bool front : SV_IsFrontFace) : SV_Target {
    if ((pick.flags & 1u) != 0 &&
        (((pick.flags & 4u)==0 && !visibleFace(pick.materialIndex,front,instances[value.identity.x])) ||
         !coveredRaster(materials[pick.materialIndex],value.uv,pick.materialIndex,value.alpha,
            rasterInputs(value.additional,0,pick.materialIndex)))) discard;
    return uint4(value.identity,pick.primitiveIndex,asuint(value.depth));
}
