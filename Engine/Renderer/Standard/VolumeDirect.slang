#pragma once
#include "Deferred.slang"
#include "LightSampling.slang"
#include "EmitterStrata.slang"

// Stratify visible area samples over the cluster's discrete distribution.
// Select once per group of four or eight rays. Nearby mesh sources are
// integrated over directions outside this distribution.
float3 volumeLampPage(SurfaceBRDF s,float3 p,float3 face,uint2 pixel,uint page,uint2 mask) {
    if (!any(mask)) return 0;
    uint2 eligible = 0;
    float total = 0;
    NearEmitters nearby = (NearEmitters)0;
    [unroll] for (uint word = 0; word < 2; ++word) {
        uint bits = mask[word];
        while (bits != 0) {
            uint bit = bits & (0u-bits), i = 64*page+32*word + firstbitlow(bits);
            bits ^= bit;
            PointSource light = sourceAt(i);
            if (nearEmitter(light,p)) {
                nearby.includeLight(i,light);
                continue;
            }
            float w = importance(s,p,face,light,false);
            if (w > 0) eligible[word] |= bit;
            total += w;
        }
    }
    uint phase = (camera.flags & 1u) != 0 ? camera.phase : 0;
    uint batches = phase == 0 || camera.raySamples == 4 ? 2u : 1u;
    // Keep eight directions on an initial view or at night on High.
    // Make the decision before drawing any source or visibility sample.
    bool weak = total < grid[0].photometry.x*.00025 && nearby.reach == 0;
    uint paths = phase != 0 && (camera.raySamples == 1 || (camera.raySamples == 2 && weak)) ? 4u : 8u;
    uint start = phase == 0 ? 0u : 2u + (phase-1u)*batches;
    float3 result = gatherNearby(s,p,face,nearby,pixel,phase,paths*batches,false);
    if (!(total > 0) || !isfinite(total)) return result;

    float step = total/float(paths);
    float last = asfloat(asuint(total)-1u);
    [loop] for (uint k = 0; k < batches; ++k) {
        SampleSequence rng = sequenceAt(pixel,start+k,34337u);
        float4 shift = float4(0,1,2,3) + nextPair(rng).x;
        EmitterStrata first = {min(shift*step,last),0,0};
        EmitterStrata second = {min((shift+4)*step,last),0,0};
        float prefix = 0;
        [unroll] for (uint word = 0; word < 2; ++word) {
            uint bits = eligible[word];
            while (bits != 0) {
                uint i = 64*page+32*word+firstbitlow(bits);
                bits &= bits-1;
                float end = prefix + importance(s,p,face,sourceAt(i),false);
                first.visit(i,prefix,end);
                if (paths > 4) second.visit(i,prefix,end);
                prefix = end;
            }
        }
        float2 area = nextPair(rng);
        [loop] for (uint j = 0; j < paths; ++j) {
            uint slot = j & 3u;
            uint index = j < 4 ? first.index[slot] : second.index[slot];
            float width = j < 4 ? first.width[slot] : second.width[slot];
            LightReservoir selected = {index,width,step/float(batches)};
            result += visibleSource(selected,s,p,face,emitterSequence(j,paths,area),false);
        }
    }
    return result;
}

float3 volumeLampsAt(SurfaceBRDF s,float3 p,float3 face,uint2 pixel) {
    uint cell=lightCell(p,object.viewProjection);
    float3 result=0;
    [loop] for (uint page=0;page<sourcePages();++page)
        result+=volumeLampPage(s,p,face,pixel,page,grid[page].masks[cell]);
    return result;
}
