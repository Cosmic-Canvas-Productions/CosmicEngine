struct SurfaceConstants {
    uint packets, groups, iteration, points;
    uint period, warmup, motion, links;
    uint lampRays, movingOnly, sunMotion, sunHistory;
    uint stationary, firstMobile, motionCells;
};
[[vk::push_constant]] ConstantBuffer<SurfaceConstants> update;

// The selector and dense hardware and software paths test the same
// receiver, links and projection table, including their tolerance.
static const uint compactShadowReplay = 512u;

// Test only sources that have no permanent blocker. This is the same
// finite-cone overlap used by cards::Beam::affects, here for one exact
// world position. Near-parallel rays and shared light bits err toward
// refreshing the sample. No stochastic rejection is involved.
bool needsRelight(StructuredBuffer<uint4> cardMap, float3 p, uint sources) {
    uint table = update.packets + update.groups;
    [loop] while (sources != 0) {
        uint bit = firstbitlow(sources);
        sources &= sources-1;
        uint2 group = cardMap[table+bit].xy;
        [loop] for (uint j = 0; j < group.y; ++j) {
            uint index = table + group.x + j*4;
            float4 lower = asfloat(cardMap[index]);
            float3 upper = asfloat(cardMap[index+1].xyz);
            float3 a = asfloat(cardMap[index+2].xyz), b = asfloat(cardMap[index+3].xyz);
            float3 ta = (p-upper)*a, tb = (lower.xyz-p)*b;
            float3 first = max(select(a>0,ta,0),select(b>0,tb,0));
            float3 last = min(select(a>0,lower.www,ta),select(b>0,lower.www,tb));
            float entry = max(0,max(first.x,max(first.y,first.z)));
            float exit = min(lower.w,min(last.x,min(last.y,last.z)));
            if (entry <= exit*(1+1e-5) + 1e-6) return true;
        }
    }
    return false;
}
