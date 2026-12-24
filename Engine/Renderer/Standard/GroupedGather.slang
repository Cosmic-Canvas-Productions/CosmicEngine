// Two arrays of tile capacity. The broad list shares one array with the
// back of the layered list. The general list shares the other array with
// the front of the layered list. This lets a broad receiver retry in the
// general list without ever writing into the list being consumed.
#define COSMIC_GROUPED_GATHER 1
#include "StandardDeferred.slang"

[[vk::binding(25,3)]] [vk::image_format("rgba16f")] RWTexture2D<float4> diffuseOutput;
[[vk::binding(26,3)]] [vk::image_format("rgba16f")] RWTexture2D<float4> glossyOutput;
[[vk::binding(27,3)]] RWStructuredBuffer<uint> rayQueue;

// Broad and sheet passes run independently. Each appends to the back
// of the other array, opposite that pass's input. Front tokens and back
// tokens always represent disjoint receivers within a given array.
// Tile-local x uses at most 14 bits. Store the actual sample budget
// separately from the sort key to keep every pixel's estimator intact.
static const uint lowBit = 1u << 14;
static const uint burstBit = 1u << 15;

uint2 tileOrigin() { return uint2(object.tileX,object.tileY); }

uint slotFor(bool layered, bool back, uint index) {
    uint capacity = object.tilePixels;
    // A pack without the optional narrow opaque program keeps the
    // five-word layout. The extra counter follows the sheet retries.
    uint header = (object.materialIndex & 8u) != 0 ? 6u : 5u;
    return header + (layered != back ? capacity : 0u) + (back ? capacity-1u-index : index);
}

groupshared uint totals[4];
groupshared uint first[4];
groupshared uint tileReuse;

[shader("compute")]
[numthreads(16,16,1)]
void classifyCS(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    if (lane < 4) totals[lane] = 0;
    uint2 pixel = tileOrigin() + id.xy;
    bool valid = all(pixel < uint2(round(rcp(camera.texel))));
    // The rotating variance probe covers exactly one aligned 16x16
    // workgroup. Even a partial tile always has a valid lane zero.
    if (lane == 0) tileReuse = adaptiveGather() && reuseBudget(pixel) ? lowBit : 0u;
    // Both the counters and the tile decision are consumed below.
    GroupMemoryBarrierWithGroupSync();
    uint category = 0, index = 0, budget = 0;
    bool paired = false;
    uint diffuseIndex = 0;
    if (valid) {
        float4 props = surfaceImage.Load(int3(pixel,0));
        uint kind = uint(round(props.w*255));
        if (kind == 2 || kind == 5 || sceneDepth.Load(int3(pixel,0)) <= 0) {
            diffuseOutput[pixel] = 0;
            glossyOutput[pixel] = 0;
            valid = false;
        } else {
            bool layer = props.z > 0 || sheetKind(kind);
            bool reduced = tileReuse != 0;
            bool boost = extraBudget(float2(pixel)+0.5,reduced);
            if (tileReuse != 0 && reduced && !boost && shareBroad(pixel,props)) {
                diffuseOutput[pixel] = float4(0,0,0,-1);
                glossyOutput[pixel] = 0;
                valid = false;
            } else {
                bool sharp = !layer && (kind == 1 || props.x < (adaptiveCut() ? .60 : .48));
                category = (layer ? 2u : 0u) + uint(sharp || boost);
                if (layer && (object.materialIndex & 2u) != 0)
                    category = sheetKind(kind) && props.x >= .48 ? 2u : 3u;
                budget = boost ? burstBit : reduced ? lowBit : 0u;
                InterlockedAdd(totals[category],1u,index);
                // A narrow sheet occupies one slot in each array. The
                // opposite ends hold only ordinary, non-sheet receivers.
                paired = (object.materialIndex & 32u) != 0 && category == 3 && sheetKind(kind);
                if (paired) InterlockedAdd(totals[2],1u,diffuseIndex);
            }
        }
    }

    // One global reservation for each nonempty local list. Keep neighbors
    // together for texture locality without assuming a hardware wave size.
    GroupMemoryBarrierWithGroupSync();
    if (lane < 4 && totals[lane] != 0) {
        uint address;
        InterlockedAdd(rayQueue[lane],totals[lane],address);
        first[lane] = address;
    }
    GroupMemoryBarrierWithGroupSync();
    if (!valid) return;
    uint address = slotFor(category >= 2,(category & 1u) != 0,first[category]+index);
    uint token = id.x | (id.y << 16) | budget;
    rayQueue[address] = token;
    if (paired) rayQueue[slotFor(true,false,first[2]+diffuseIndex)] = token;
}

[shader("compute")]
[numthreads(64,1,1)]
void groupedCS(uint3 id : SV_DispatchThreadID) {
    uint index = id.y*(256u*64u) + id.x;
#ifdef COSMIC_BASE_GATHER
    const uint category = 0;
#else
    const uint category = 2;
#endif
#ifdef COSMIC_BROAD_GATHER
    // Do not load the retry counter while other waves are appending.
    uint frontCount = rayQueue[category], backCount = 0;
#elif defined(COSMIC_SHORT_GATHER)
    uint frontCount = 0, backCount = rayQueue[category+1];
#else
    const uint specialized = category == 0 ? 1u : 2u;
    uint frontCount = (object.materialIndex & specialized) != 0 ? 0u : rayQueue[category];
    uint backCount = rayQueue[category+1];
    const uint narrow = category == 0 ? 8u : 4u;
    if ((object.materialIndex & narrow) != 0) {
        frontCount = rayQueue[5-category/2];
        backCount = 0;
    }
#endif
    if (index >= frontCount+backCount) return;
    bool back = index >= frontCount;
    uint offset = back ? index-frontCount : index;
    uint token = rayQueue[slotFor(category == 2,back,offset)];
    uint2 pixel = tileOrigin() + uint2(token & (lowBit-1u), token >> 16);
#if defined(COSMIC_SHORT_GATHER) && !defined(COSMIC_BASE_GATHER)
    // Share the back list, with disjoint pixel ownership and a common
    // atomic retry counter. Only one reader may process each token.
    if ((object.materialIndex & 16u) != 0) {
        float4 props = surfaceImage.Load(int3(pixel,0));
        bool water = !sheetKind(round(props.w*255)) && props.z > 0;
#ifdef COSMIC_COAT_GATHER
        if (!water) return;
#else
        if (water) return;
#endif
    }
#endif
    bool burst = (token & burstBit) != 0;
    bool reduced = (token & lowBit) != 0;
    // Keep pixel centers, sequence identities and camera sample ordinals
    // independent of queue reservation order and workgroup scheduling.
    LightSamples result = gatherWork(float4(float2(pixel)+0.5,0,1),burst,reduced);
#ifdef COSMIC_BROAD_GATHER
#ifdef COSMIC_SHEET_DIFFUSE
    // A narrow sheet already owns a token in the reflection pass.
    // Publish its diffuse result or its failure there before the barrier.
    if (surfaceImage.Load(int3(pixel,0)).x < .48) {
        diffuseOutput[pixel] = result.diffuse;
        return;
    }
#endif
    if (result.diffuse.w < 0) {
        // A broad failure can append one token. The other end of this
        // array holds only receivers of the opposite material class.
        uint retry;
        InterlockedAdd(rayQueue[category+1],1u,retry);
        rayQueue[slotFor(category == 2,true,retry)] = token;
        return;
    }
#elif defined(COSMIC_SHORT_GATHER)
    bool retryPixel = result.diffuse.w < 0;
#ifdef COSMIC_SHEET_MIRROR
    // If either pass failed, let the full integrator overwrite both
    // outputs. Never read a partial result from an unpaired pack.
    if (!retryPixel) {
        if ((object.materialIndex & 32u) == 0) retryPixel = true;
        else retryPixel = diffuseOutput[pixel].w < 0;
    }
#endif
    if (retryPixel) {
        // Both broad readers have finished. Each back token has one
        // owner, so all retries still fit in the corresponding front.
        uint retry;
        InterlockedAdd(rayQueue[5-category/2],1u,retry);
        rayQueue[slotFor(category == 2,false,retry)] = token;
        return;
    }
#endif
#ifndef COSMIC_SHEET_MIRROR
    diffuseOutput[pixel] = result.diffuse;
#endif
    glossyOutput[pixel] = result.glossy;
}
