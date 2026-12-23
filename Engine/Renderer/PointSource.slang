#pragma once

struct PointSource {
    float4 positionRange;
    float4 intensityRadius;
    uint first, triangles, owner;
    float area;
    float4 normalX, normalY, normalZ, plane, areas;
    uint4 ends;
};

// l points *towards* the source. Half the squared chord of the reverse
// ray gives 1-cos(theta) accurately, including very narrow beams.
float spotWeight(PointSource source, float3 l) {
    float3 chord = l+source.normalX.xyz;
    float x = saturate((source.normalX.w-.5*dot(chord,chord))*source.normalY.x);
    return x*x;
}
