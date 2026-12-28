struct SurfaceConstants {
    uint packets, groups, iteration, points;
    uint period, warmup, motion, links;
    uint lampRays, movingOnly, sunMotion, sunHistory;
    uint stationary, firstMobile, motionCells, replayOffset;
    uint resolvePending, pathOffset, pathRows;
    uint preserveHeld;
};
[[vk::push_constant]] ConstantBuffer<SurfaceConstants> update;

// The selector and dense hardware and software paths test the same
// receiver, links and projection table, including their tolerance.
static const uint compactShadowReplay = 512u;
// A settled pose has a dense light solution and unchanged world positions.
static const uint settledPose = 1024u;

bool intersectsBeam(StructuredBuffer<uint4> cardMap, float3 p, uint index) {
    float4 lower = asfloat(cardMap[index]);
    float3 upper = asfloat(cardMap[index+1].xyz);
    float3 a = asfloat(cardMap[index+2].xyz), b = asfloat(cardMap[index+3].xyz);
    float3 ta = (p-upper)*a, tb = (lower.xyz-p)*b;
    float3 first = max(select(a>0,ta,0),select(b>0,tb,0));
    float3 last = min(select(a>0,lower.www,ta),select(b>0,lower.www,tb));
    float entry = max(0,max(first.x,max(first.y,first.z)));
    float exit = min(lower.w,min(last.x,min(last.y,last.z)));
    return entry <= exit*(1+1e-5) + 1e-6;
}

// Capture and selection borrow the bounce grid offset for rigid slabs.
// Unavailable optional data always keeps the broad CPU decision.
bool inRigidShadow(StructuredBuffer<uint4> cardMap, float3 p, uint mask) {
    if (update.motionCells == 0 || mask == 0) return true;
    [loop] while (mask != 0) {
        uint j = firstbitlow(mask);
        mask &= mask-1;
        if (intersectsBeam(cardMap,p,update.motionCells+4*j)) return true;
    }
    return false;
}

// Test only sources that have no permanent blocker. This is the same
// finite-cone overlap used by cards::Beam::affects, here for one exact
// world position. Near-parallel rays and shared light bits err toward
// refreshing the sample. No stochastic rejection is involved.
uint touchedSources(StructuredBuffer<uint4> cardMap, float3 p, uint sources, bool firstOnly) {
    uint affected = 0;
    uint table = update.packets + update.groups;
    [loop] while (sources != 0) {
        uint bit = firstbitlow(sources);
        sources &= sources-1;
        uint2 group = cardMap[table+bit].xy;
        [loop] for (uint j = 0; j < group.y; ++j) {
            uint index = table + group.x + j*4;
            if (intersectsBeam(cardMap,p,index)) {
                affected |= 1u << bit;
                if (firstOnly) return affected;
                break;
            }
        }
    }
    return affected;
}

bool needsRelight(StructuredBuffer<uint4> cardMap, float3 p, uint sources) {
    return touchedSources(cardMap,p,sources,true) != 0;
}

// For up to 30 fixed mesh lights the low N bits of the replay word
// start as eligibility bits. A linked light can reuse its bit to mean
// all clear (1) or all blocked (0). OR with the original links to recover
// the full eligibility mask for the RNG. Mixed states use one exception
// bit per linked light in rank order, spilling to a global veto at bit 30.
// Bit 31 records whether sampling the sun consumed the first pair.
static const uint replayVeto = 1u << 30;
static const uint solarPair = 1u << 31;
uint replayException(uint slot) {
    return 1u << min(update.points + slot,30u);
}

// A receiver and its replay must use the same angular strata.
uint meshPaths(PointSource source, float3 p) {
    if ((update.motion & 64u) == 0) return 4;
    float d = max(0,length(source.positionRange.xyz-p) - source.intensityRadius.w);
    float3 intensity = source.intensityRadius.rgb;
    float power = max(intensity.x,max(intensity.y,intensity.z));
    float daylight = grid[0].photometry.x*d*d;
    if (power < .00015*daylight) return power < .000045*daylight ? 1u : 2u;
    return 4;
}
