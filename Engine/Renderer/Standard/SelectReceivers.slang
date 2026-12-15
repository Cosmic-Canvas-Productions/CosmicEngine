#include "Standard.slang"
#include "SurfaceConstants.slang"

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
