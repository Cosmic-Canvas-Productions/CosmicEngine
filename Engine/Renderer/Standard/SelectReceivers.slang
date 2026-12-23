#include "Standard.slang"
#include "SurfaceConstants.slang"

#ifndef COSMIC_SELECT_MOTION
// The task table belongs to a single fenced camera slot. The CPU
// clears the append count after acquiring that slot. During a pure
// light update its otherwise unused tail can hold one ID per texel.
[[vk::binding(4,3)]] RWByteAddressBuffer tasks;
[[vk::binding(5,3)]] ByteAddressBuffer receivers;
groupshared uint count;
groupshared uint first;

[shader("compute")]
[numthreads(64,1,1)]
void selectReceiversCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    uint id = group.y*256 + group.x;
    if (id >= update.groups) return;
    if (lane == 0) count = 0;
    GroupMemoryBarrierWithGroupSync();
    uint4 task = tasks.Load4(16*(update.packets+id));
    uint4 map = tasks.Load4(16*task.x);
    uint address = (map.z & 0x7fffffffu) + task.y + lane;
    bool keep = lane < (task.z & 255u);
    // Geometry and coverage are fixed throughout this update. Posed
    // charts also carry running lamp history and must always advance.
    if (keep && (map.y & 0x80000000u) == 0)
        keep = movingLightAt(asfloat(receivers.Load3(32*address)));

    uint index = 0;
    if (keep) InterlockedAdd(count,1,index);
    GroupMemoryBarrierWithGroupSync();
    uint tail = (update.packets+update.groups)*16;
    if (lane == 0 && count != 0) tasks.InterlockedAdd(tail,count,first);
    GroupMemoryBarrierWithGroupSync();
    if (keep) tasks.Store(tail+16+4*(first+index),id*64+lane);
}
#else
[[vk::binding(4,3)]] StructuredBuffer<uint4> cardMap;
[[vk::binding(5,3)]] ByteAddressBuffer receivers;
// Transport overwrites this frame's bounce output after capture.
// Borrow its sample words for a count and up to 256 one-byte IDs.
// Every batch owns 65 words and needs no cross-group synchronization.
[[vk::binding(7,3)]] RWByteAddressBuffer queue;

groupshared uint ids[256];
groupshared uint count;

[shader("compute")]
[numthreads(256,1,1)]
void selectReceiversCS(uint3 group : SV_GroupID, uint thread : SV_GroupIndex) {
    uint bin = group.y*256 + group.x;
    if (bin*4 >= update.groups) return;
    if (thread == 0) count = 0;
    GroupMemoryBarrierWithGroupSync();
    uint id = bin*4 + thread/64;
    uint lane = thread&63u;
    bool keep = false;
    if (id < update.groups) {
        uint4 task = cardMap[update.packets+id];
        uint4 map = cardMap[task.x];
        uint address = (map.z & 0x7fffffffu) + task.y + lane;
        keep = lane < (task.z & 255u);
        if (keep && (map.y & 0x80000000u) == 0) {
            uint packed = receivers.Load((update.links & ~3u) + address*4);
            uint mask = (1u << min(update.points,31u))-1u;
            uint sources = packed & (0x80000000u | mask);
            keep = sources != 0 && needsRelight(cardMap,asfloat(receivers.Load3(32*address)),sources);
        }
    }
    if (keep) {
        uint rank;
        InterlockedAdd(count,1,rank);
        ids[rank] = thread;
    }
    GroupMemoryBarrierWithGroupSync();
    uint start = bin*65u;
    if (thread == 0) queue.Store(16*start+12,count);
    // A dense batch has an implicit identity map, especially on cloth.
    if (count < 256 && 4*thread < count) {
        uint first = 4*thread;
        uint word = ids[first];
        [unroll] for (uint j = 1; j < 4; ++j)
            if (first+j < count) word |= ids[first+j] << (8*j);
        queue.Store(16*(start+1+thread)+12,word);
    }
}
#endif
