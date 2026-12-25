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
    // A held rig can use its last receiver positions after the first
    // dense resolve. Until then its lamp history must still advance.
    if (keep && ((map.y & 0x80000000u) == 0 || (update.motion & settledPose) != 0))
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
#include "Deferred.slang"
#include "RayMaterial.slang"

[[vk::binding(3,3)]] StructuredBuffer<uint> cards;
[[vk::binding(4,3)]] StructuredBuffer<uint4> cardMap;
[[vk::binding(5,3)]] ByteAddressBuffer receivers;
// Transport overwrites this frame's bounce output after capture.
// Borrow its sample words for a count and up to 256 one-byte IDs.
// Every batch owns 65 words and needs no cross-group synchronization.
[[vk::binding(7,3)]] RWByteAddressBuffer queue;

// An empty segment was visible at the previous capture. Any
// geometric intersection, even an alpha hole, asks for a full replay.
bool touchesPose(float3 origin, MeshSample point) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = 0.0001;
    ray.TMax = emitterSegment(origin,point,ray.Direction);
    if (ray.TMax <= ray.TMin) return false;
    if (!usableRay(origin,ray.Direction,ray.TMin,ray.TMax)) return true;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(rayWorld,RAY_FLAG_NONE,deformingMask,ray);
    while (query.Proceed()) {}
    return query.CommittedStatus() != COMMITTED_NOTHING;
}

// Match resolveRayMaterial's unquantized geometric offset and normal
// sign. The packed normal can move a silhouette query across an edge.
float3 captureFace(uint id, uint triangle) {
    uint4 packet = drawPackets[id];
    InstanceData instance = instances[packet.y];
    uint first = packet.x + 3u*triangle;
    MeshVertex a = loadVertex(indexStream[first]);
    MeshVertex b = loadVertex(indexStream[first + 1]);
    MeshVertex c = loadVertex(indexStream[first + 2]);
    float3 e1 = mul(instance.world, float4(b.position - a.position, 0)).xyz;
    float3 e2 = mul(instance.world, float4(c.position - a.position, 0)).xyz;
    float3 face = rayPlaneNormal(e1,e2);
    if (materials[packet.z].y == 5) return face;
    return captureFront(instance,face,a.normal + b.normal + c.normal,packet.z);
}

// Verify only links inside the projected pose bounds. Reject uncertain
// cases back to ordinary full capture, including all sheets and solar rays.
bool dirtyShadow(uint4 task, uint4 map, uint lane, uint address, float3 p, uint packed, uint sources, uint affected) {
    if ((affected & 0x80000000u) != 0 || asfloat(map.w) < 0) return true;
    uint proof = receivers.Load(update.replayOffset + address*4);
    if ((proof & replayVeto) != 0) return true;
    uint triangle = cards[map.y + 2*(task.y+lane)];
    float3 face = captureFace(task.x,triangle);
    if (!any(face != 0)) return true;
    float3 origin = rayStart(p,face);
    SampleSequence rng = sequenceAt(uint2(address,task.x),0,341);
    advancePairs(rng,proof>>31);
    [loop] while (affected != 0) {
        uint bit = affected & (0u-affected);
        affected ^= bit;
        PointSource source = sourceAt(firstbitlow(bit));
        SampleSequence stream = rng;
        advancePairs(stream,countbits((proof | sources) & (bit-1u)));
        float2 offset = nextPair(stream);
        uint paths = meshPaths(source,p);
        uint slot = countbits(sources & (bit-1u));
        if ((proof & replayException(slot)) != 0) return true;
        uint shift = update.points + 4*slot;
        uint live = (1u<<paths)-1u;
        if (shift+4 <= 31u) live &= packed>>shift;
        [loop] while (live != 0) {
            uint j = firstbitlow(live);
            live &= live-1;
            MeshSample point = sampleEmitter(source,p,emitterSequence(j,paths,offset));
            if (point.pdf <= 0 || dot(face,point.direction) <= 0) continue;
            if ((proof & bit) != 0) {
                if (touchesPose(origin,point)) return true;
            } else {
                // An old opaque shadow can stay dark only if a real
                // blocker remains, including the cutout coverage test.
                uint blocker;
                float3 d;
                float t = emitterSegment(origin,point,d);
                if (t <= 0.0001 || blockerTag(origin,d,t,blocker) != 1u) return true;
            }
        }
    }
    return false;
}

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
        // A newly unblocked light can be missing from the old links.
        // On a stationary receiver test the exact position before
        // committing the whole group to a fresh capture.
        bool invalidated = (task.z & 65536u) != 0;
        if (keep && invalidated && (task.z & 0xff00u) == 0)
            invalidated = inRigidShadow(cardMap,asfloat(receivers.Load3(32*address)),task.w);
        if (keep && (map.y & 0x80000000u) == 0 && !invalidated) {
            uint packed = receivers.Load((update.links & ~3u) + address*4);
            uint mask = (1u << min(update.points,31u))-1u;
            uint sources = packed & (0x80000000u | mask);
            float3 p = asfloat(receivers.Load3(32*address));
            uint affected = touchedSources(cardMap,p,sources,update.replayOffset == 0);
            keep = affected != 0;
            if (keep && update.replayOffset != 0)
                keep = dirtyShadow(task,map,lane,address,p,packed,sources,affected);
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
