#include "InstanceData.slang"

struct Candidate {
    float4 lower;
    float4 upper;
    uint4 draw; // indexCount, firstIndex, instance slot, generation
};

struct CullView {
    float4 planes[6];
    uint totalBatches;
    uint firstBatch;
    uint compact;
    uint packetIds;
};

[[vk::push_constant]] ConstantBuffer<CullView> view;
[[vk::binding(0, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(1, 0)]] StructuredBuffer<Candidate> packets;
[[vk::binding(2, 0)]] StructuredBuffer<uint4> batches;
// One uint count per batch, then tightly packed VkDrawIndexedIndirectCommand records.
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> commands;

bool intersects(Candidate packet) {
    uint slot = packet.draw.z;
    uint4 id = instances[slot].identity;
    if (id.w != 1 || id.y != packet.draw.w || id.x != slot) return false;
    float4x4 world = instances[slot].world;
    [unroll] for (uint i = 0; i < 6; ++i) {
        // Pull the plane into local space. The farthest corner along the
        // normal remains conservative under mirroring, shear and scaling.
        float4 plane = mul(view.planes[i], world);
        float3 corner = select(plane.xyz >= 0, packet.upper.xyz, packet.lower.xyz);
        if (dot(plane.xyz, corner) + plane.w < 0) return false;
    }
    return true;
}

groupshared uint prefix[64];

[shader("compute")]
[numthreads(64, 1, 1)]
void visibilityCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    uint batchIndex = view.firstBatch + group.x;
    uint2 batch = batches[batchIndex].xy;
    bool valid = lane < batch.y;
    Candidate packet = (Candidate)0;
    uint keep = 0;
    if (valid) {
        packet = packets[batch.x + lane];
        keep = intersects(packet) ? 1 : 0;
    }

    // Inclusive scan within a bounded material run. All lanes participate,
    // including padding. Stable scatter preserves draw order for decals.
    prefix[lane] = keep;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 1; stride < 64; stride <<= 1) {
        uint addend = 0;
        if (lane >= stride) addend = prefix[lane - stride];
        GroupMemoryBarrierWithGroupSync();
        prefix[lane] += addend;
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) commands[batchIndex] = prefix[63];
    if (!valid || (view.compact != 0 && keep == 0)) return;

    uint index = batch.x + (view.compact != 0 ? prefix[lane] - 1 : lane);
    uint word = view.totalBatches + 5 * index;
    commands[word] = packet.draw.x;
    commands[word + 1] = keep;
    commands[word + 2] = packet.draw.y;
    // A wide UV shader reads indices itself. With the same stride the
    // fourth word supplies VkDrawIndirectCommand.firstInstance, including
    // the source packet ID of an opaque visibility draw.
    bool ids=(view.packetIds&1u)!=0 && batches[batchIndex].w==0;
    uint firstInstance=ids ? batch.x+lane : packet.draw.z;
    commands[word + 3] = (view.packetIds&2u)!=0 ? firstInstance : 0;
    commands[word + 4] = firstInstance;
}
