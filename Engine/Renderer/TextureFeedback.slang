// Only a stratified subset of visible pixels contributes, one sample per
// tile. Reuse the material resolver's perspective and quad derivatives.
// The CPU maps packet IDs back to logical layers after this slot's fence.
#include "Deferred.slang"
[[vk::binding(0,0)]] RWStructuredBuffer<uint2> requests;
[[vk::binding(0,1)]] StructuredBuffer<InstanceData> instances;

struct FeedbackParams {
    float4x4 projection;
    uint2 size;
    uint2 tiles;
    uint width;
    float tailSide;
    float anisotropy;
};
[[vk::push_constant]] ConstantBuffer<FeedbackParams> feedback;

float benefit(Gradients grad) {
    // The two singular values of the UV Jacobian describe an ellipse
    // in the permanent mip's texels. Bound the useful minor radius by
    // the anisotropy available to the actual material sampler.
    float scale = feedback.tailSide;
    if ((camera.flags & 1u) != 0 && camera.history != 0) scale *= 0.6*camera.renderScale;
    float2 x = grad.tx.xy * scale, y = grad.ty.xy * scale;
    float a = dot(x,x), b = dot(x,y), c = dot(y,y);
    float major = sqrt(max(1e-12,0.5*(a+c+sqrt((a-c)*(a-c)+4*b*b))));
    float minor = abs(cross2(x,y))/major;
    float footprint = max(major/feedback.anisotropy,minor);
    // Preserve the logarithmic footprint down to a single texel on
    // the largest supported source. The CPU caps aggregate importance
    // separately after extracting the contribution of the finest mip.
    return isfinite(footprint) ? clamp(1-log2(max(footprint,1.0/65536)),0.015625,17.0) : 0;
}

[shader("compute")]
[numthreads(8,8,1)]
void textureFeedbackCS(uint3 thread : SV_DispatchThreadID) {
    uint2 tile = thread.xy;
    if (any(tile >= feedback.tiles)) return;
    uint index = tile.y*feedback.tiles.x+tile.x;
    uint2 origin = tile*feedback.width;
    uint2 extent = min(feedback.size-origin,uint2(feedback.width));
    uint hash = index*0x9e3779b9u+camera.phase*0x85ebca6bu;
    hash = (hash^(hash >> 16))*0x7feb352du;
    hash ^= hash >> 15;
    uint2 point = origin + (uint2(hash,hash >> 16)&65535u)%extent;
    uint2 hit = visibilityIds.Load(int3(point,0));
    uint2 result = uint2(0xffffffffu,0);
    if (hit.x != 0xffffffffu) {
        uint4 packet = drawPackets[hit.x];
        if (hit.y < primitiveCount(packet)) {
            ResolvedVertex v = resolveVertex(packet,hit,instances[packet.y],feedback.projection,float2(point)+0.5);
            // Give edge tiles their actual area, including sub-tile views.
            result = uint2(hit.x,asuint(benefit(v.grad)*float(extent.x*extent.y)));
        }
    }
    requests[index] = result;
}
