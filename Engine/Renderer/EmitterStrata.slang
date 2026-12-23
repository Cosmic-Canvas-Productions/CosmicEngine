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
