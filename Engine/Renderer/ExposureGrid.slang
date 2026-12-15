#include "LocalExposure.slang"

struct GridPush {
    uint2 size;
    uint cell;
    uint vertical;
    float2 inverse;
};
[[vk::push_constant]] ConstantBuffer<GridPush> grid;
[[vk::binding(1,0)]] [vk::image_format("rgba16f")] RWTexture3D<float4> outputGrid;

#ifdef COSMIC_GRID_BLUR
[[vk::binding(0,0)]] Sampler3D<float4> inputGrid;

float4 pairAt(float3 uvw, float3 delta) {
    return inputGrid.SampleLevel(uvw - delta, 0) + inputGrid.SampleLevel(uvw + delta, 0);
}

[shader("compute")]
[numthreads(8,8,1)]
void filterExposureCS(uint3 p : SV_DispatchThreadID) {
    if (any(p.xy >= grid.size)) return;
    float3 uvw = (float3(p) + 0.5) * float3(grid.inverse, 1.0 / gridBins);
    float3 axis = grid.vertical != 0 ? float3(0, grid.inverse.y, 0) : float3(grid.inverse.x, 0, 0);
    // Separable 13-tap Gaussian, sigma = two cells. Each linear lookup
    // combines two adjacent taps, without pre-dividing by the local mass.
    float4 s = 0.199675627 * inputGrid.SampleLevel(uvw, 0);
    s += 0.297322513 * pairAt(uvw, 1.407333400 * axis);
    s += 0.091848343 * pairAt(uvw, 3.294214972 * axis);
    s += 0.010991331 * pairAt(uvw, 5.201813222 * axis);
    outputGrid[p] = s;
}
#else
[[vk::binding(0,0)]] Sampler2D<float4> resolved;
groupshared int counts[gridBins];
groupshared int residual[gridBins];
groupshared int firstMoment[gridBins];

[shader("compute")]
[numthreads(16,16,1)]
void buildExposureCS(uint3 group : SV_GroupID, uint3 tid : SV_GroupThreadID, uint lane : SV_GroupIndex) {
    if (lane < gridBins) {
        counts[lane] = 0;
        residual[lane] = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    uint2 begin = group.xy * grid.cell;
    uint2 end = min(begin + grid.cell, grid.size);
    for (uint y = begin.y + tid.y; y < end.y; y += 16) {
        for (uint x = begin.x + tid.x; x < end.x; x += 16) {
            float f = exposureIndex(resolved.Load(int3(x,y,0)).rgb);
            int i = min(int(f), gridBins - 2);
            int upper = int(round(256 * (f - i)));
            // Split unit mass and its signed first moment between adjacent
            // bins. The residual is bounded by 16384 per pixel. At 64x64
            // even the worst collision is exactly representable in int32.
            int delta = upper * (256 - upper);
            InterlockedAdd(counts[i], 256 - upper);
            InterlockedAdd(counts[i+1], upper);
            InterlockedAdd(residual[i], delta);
            InterlockedAdd(residual[i+1], -delta);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane < gridBins) firstMoment[lane] = counts[lane] * int(lane);
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint d = gridBins / 2; d > 0; d >>= 1) {
        if (lane < d) firstMoment[lane] += firstMoment[lane + d];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane >= gridBins) return;

    // Convolve in range while the entire column is still resident. The
    // last two channels carry unconditioned moments for the broad base.
    float2 s = 0;
    [unroll] for (int j = -5; j <= 5; ++j) {
        int i = int(lane) + j;
        if (i >= 0 && i < gridBins) {
            float n = float(counts[i]);
            float stops = (gridFloor + i * gridSpacing) * n + (gridSpacing / 256) * residual[i];
            s += exp2(-0.2 * j * j) * float2(stops, n);
        }
    }
    float n = float((end.x - begin.x) * (end.y - begin.y)) * 256;
    float sum = gridFloor * n + gridSpacing * firstMoment[0];
    // Keep sparse slices in FP16's normal range. Preserve the true mass
    // of partial cells on the right and bottom edges.
    outputGrid[uint3(group.xy,lane)] = float4(s, sum, n) * (64.0 / (256 * grid.cell * grid.cell));
}
#endif
