struct Reduction {
    float2 inverseDepth;
    float radius;
    uint first;
    uint2 sourceSize;
    uint2 destSize;
};
[[vk::push_constant]] ConstantBuffer<Reduction> reduce;
[[vk::binding(0, 0)]] Texture2D<float2> sourceImage;

[shader("fragment")]
float2 depthPyramidPS(float4 position : SV_Position) : SV_Target {
    uint2 p = uint2(position.xy);
    if (reduce.first != 0) {
        float depth = sourceImage.Load(int3(p, 0)).x;
        float z = reduce.first == 2 ? lerp(reduce.inverseDepth.y,reduce.inverseDepth.x,depth) :
                                     rcp(depth * reduce.inverseDepth.x + reduce.inverseDepth.y);
        return float2(depth, depth > 0 ? z : 0);
    }

    // Include every texel whose footprint overlaps the destination. An odd
    // dimension needs three taps, and a collapsed axis needs only one.
    uint2 lo = (p * reduce.sourceSize) / reduce.destSize;
    uint2 hi = ((p + 1) * reduce.sourceSize + reduce.destSize - 1) / reduce.destSize;
    float farDepth = 1.0, farZ = 0.0;
    float samples[9];
    uint count = 0;
    for (uint y = lo.y; y < hi.y; ++y) {
        for (uint x = lo.x; x < hi.x; ++x) {
            float2 d = sourceImage.Load(int3(x, y, 0));
            farDepth = min(farDepth, d.x);
            farZ = max(farZ, d.y);
            samples[count++] = d.y;
        }
    }

    // Clear depth propagates to all conservative ancestors. The independent
    // linear-depth channel rejects foreground outliers near silhouettes.
    float sum = 0, weight = 0;
    for (uint i = 0; i < count; ++i) {
        float z = samples[i];
        float w = z > 0 ? 1 - smoothstep(0.1 * reduce.radius, 0.6 * reduce.radius, farZ - z) : 0;
        sum += z * w;
        weight += w;
    }
    return float2(farDepth, weight > 0 ? sum / weight : 0);
}
