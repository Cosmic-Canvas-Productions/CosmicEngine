#pragma once

// Systematic resampling of the discrete emitter distribution. A single
// scrambled shift places one target in each stratum. A bright source can
// receive multiple points. Each point still draws its own area sample.
struct EmitterStrata {
    float4 target;
    uint4 index;
    float4 width;

    [mutating]
    void visit(uint i, float lo, float hi) {
        bool4 here = (lo <= target) & (target < hi);
        index = select(here,i,index);
        width = select(here,hi-lo,width);
    }
};

// A cache receiver stores irradiance / pi on one geometric side. The
// sheet's other hemisphere has a separate address and sampling stream.
// A history weight of one keeps the previous packed value unchanged.
float3 movingEmitterLight(float3 p, float3 n, float3 face, uint count, uint2 pixel,
                          uint phase, uint paths, uint block, inout float history) {
    SurfaceBRDF b = (SurfaceBRDF)0;
    b.n = n;
    b.diffuse = 1;
    float total = 0;
    NearEmitters nearby = (NearEmitters)0;
    for (uint i = 0; i < count; ++i) {
        PointSource source = grid[0].points[i];
        if (nearEmitter(source,p)) nearby.includeLight(i,source);
        else total += importance(b,p,face,source,true);
    }
    // The full proposal mass is known before drawing any visibility
    // sample. Only halve the budget when the local light estimate is
    // below 0.2% of the incident sun. Close mesh emitters keep all eight
    // paths since their contribution is outside this distribution.
    uint seed = 7919u;
    if ((update.motion & 32u) != 0 && nearby.reach == 0 && total < grid[0].photometry.x*0.002) {
        paths = 4;
        // The two history thresholds require less than 23 mm and 5.3 mm
        // of travel respectively. Fast motion, sharp turns and fresh
        // coverage still sample now. Atlas blocks keep a stable phase
        // even if unrelated work is pruned from the dispatch.
        if (total > 0 && history > .66) {
            uint shift = history > .82 ? 2u : 1u;
            if (((hash32(block) ^ phase) & ((1u << shift)-1u)) != 0) {
                history = 1;
                return 0;
            }
            // Advance each stream once per refresh. Double the travel
            // decay and cap the lifetime of the slower stream.
            phase >>= shift;
            seed = shift == 2 ? 78767u : 77533u;
            history = min(history * history / .875, .8);
        }
    }
    float3 result = gatherNearby(b,p,face,nearby,pixel,phase,paths,true);
    if (!(total > 0) || !isfinite(total)) return result;

    // Evaluate the prefix again rather than spilling a variable-length
    // table. Match each target to [lo,hi) using the actual rounded width.
    SampleSequence rng = sequenceAt(pixel, phase, seed);
    float4 shift = float4(0,1,2,3) + nextPair(rng).x;
    float step = total/paths;
    float last = asfloat(asuint(total)-1u);
    EmitterStrata first = {min(shift*step,last),0,0};
    EmitterStrata second = {min((shift+4)*step,last),0,0};
    float prefix = 0;
    for (uint i = 0; i < count; ++i) {
        if (nearby.contains(i)) continue;
        float end = prefix + importance(b,p,face,grid[0].points[i],true);
        first.visit(i,prefix,end);
        if (paths > 4) second.visit(i,prefix,end);
        prefix = end;
    }

    float2 area = nextPair(rng);
    [loop] for (uint j = 0; j < paths; ++j) {
        uint slot = j & 3u;
        uint index = j < 4 ? first.index[slot] : second.index[slot];
        float width = j < 4 ? first.width[slot] : second.width[slot];
        // visibleSource multiplies by total / weight. Folding the path
        // count into the numerator gives (1/N) / P(emitter).
        LightReservoir selected = {index,width,step};
        result += visibleSource(selected,b,p,face,emitterSequence(j,paths,area),true);
    }
    return result;
}

// Preserve incoming lamp irradiance independently of material reflectance
// and direct solar visibility. Shared exponent, linear eight-bit mantissas.
uint packLamp(float3 lamp) {
    lamp = clamp(lamp,0,1e30);
    uint code = (asuint(max(lamp.x,max(lamp.y,lamp.z))) >> 23) + 1u;
    if (code < 8u) return 0u;
    uint3 bits = uint3(round(lamp*(255.0/asfloat(code<<23))));
    return bits.r | (bits.g<<8) | (bits.b<<16) | (code<<24);
}

float3 unpackLamp(uint packed) {
    uint3 bits = uint3(packed,packed>>8,packed>>16) & 255u;
    return float3(bits) * (asfloat((packed>>24)<<23)/255.0);
}

// Only lamp irradiance gets a temporal filter. The current BRDF and
// current solar visibility always apply immediately, including on pause.
float lampRetention(float3 p, float3 n, uint address, bool movingLight) {
    SurfaceSample old = readSurface(address);
    if ((old.diffuse & uncoveredTexel) != 0) return 0;
    float travel = length(old.position - p);
    float angle = dot(cardNormal(old.normals>>16),n);
    return (movingLight ? 0.3 : 0.875) * exp2(-18*travel) * smoothstep(0.82,0.995,angle);
}
