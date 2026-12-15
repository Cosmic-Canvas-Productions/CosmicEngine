#pragma once

// Stabilize the directions sampled by neighboring estimates. Evaluate
// lighting with the actual, unsnapped material. Only the proposal changes.
struct CosineProposal {
    float3 primary, residual;
    float residualLength, invSum;
    static const float share = 0.985;

    float3 axis(SampleSequence rng) {
        float choice = scrambledCoordinate(rng.index,hash32(rng.stream ^ 0x85ebca6bu));
        return choice < share*invSum ? primary : residual/residualLength;
    }

    // Solid angle density times pi. The two positive parts together
    // cover every direction with dot(n,d) > 0, including the terminator.
    float densityPi(float3 d) {
        return invSum*(share*max(0,dot(primary,d))+max(0,dot(residual,d)));
    }
};

CosineProposal cosineProposal(float3 n) {
    CosineProposal q;
    q.primary = normalize(round(n*64.0));
    q.residual = n-CosineProposal::share*q.primary;
    q.residualLength = length(q.residual);
    q.invSum = rcp(CosineProposal::share+q.residualLength);
    return q;
}

// Broad reflections share the primary orientation. The angular chord
// error of rounding and normalizing is at most sqrt(3)/64. Keep the true
// axis at grazing views so V+L remains in the proposal's upper hemisphere
// for every contributing L. Sharp lobes use the exact VNDF separately.
SurfaceBRDF reflectionProposal(SurfaceBRDF material, float3 axis) {
    float facing = dot(axis,material.v);
    if (facing > 0.04) {
        material.n = axis;
        material.nv = facing;
    }
    return material;
}
