// The standard overlay projects the currently posed vertex through this
// same pair of matrices. Cover its triangles even if the new mip makes
// a texel transparent. Its old opacity is part of the accumulated color.
#include "InstanceData.slang"
[[vk::binding(0,1)]] StructuredBuffer<InstanceData> instances;

struct Region {
    float4x4 viewProjection;
    uint samples;
};
[[vk::push_constant]] ConstantBuffer<Region> region;

[shader("vertex")]
float4 decalHistoryVS(float3 position : POSITION, uint slot : SV_VulkanInstanceID) : SV_Position {
    float3 world = mul(instances[slot].world,float4(position,1)).xyz;
    return mul(region.viewProjection,float4(world,1));
}

[shader("fragment")]
float decalHistoryPS() : SV_Target {
    // MIN blending selects the most recent change across overlaps.
    return float(region.samples)/255.0;
}
