struct Meter {
    uint2 size;
    uint reset;
    float dt;
    float baseline, compensation, key, center;
    float lowEV, highEV, lowPercentile, highPercentile;
    float speedUp, speedDown;
    uint manual;
};
[[vk::push_constant]] ConstantBuffer<Meter> meter;
[[vk::binding(0,0)]] Texture2D<float4> sensor;
[[vk::binding(1,0)]] StructuredBuffer<float4> previous;
[[vk::binding(2,0)]] RWStructuredBuffer<uint> bins;
[[vk::binding(3,0)]] RWStructuredBuffer<float4> result;

// Separate local histogram storage from the small host-readable result.
// The lens consumes the latter directly without a CPU round trip.
static const uint count = 256;
static const float minimum = -16;
static const float spacing = 48.0 / 255;
groupshared uint tile[256];

[shader("compute")]
[numthreads(256,1,1)]
void resetMeterCS(uint lane : SV_GroupIndex) {
    bins[lane] = 0;
}

[shader("compute")]
[numthreads(16,16,1)]
void meterCS(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    tile[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    uint2 p = id.xy * 2;
    if (all(p < meter.size)) {
        uint2 q = min(p+1,meter.size-1);
        float3 rgb = sensor.Load(int3(p,0)).rgb + sensor.Load(int3(q,0)).rgb +
                     sensor.Load(int3(p.x,q.y,0)).rgb + sensor.Load(int3(q.x,p.y,0)).rgb;
        float y = dot(rgb, float3(0.2126,0.7152,0.0722)) * 0.25;
        float2 offset = (float2(p) + 1) * (2.0 / float2(meter.size)) - 1;
        float center = exp2(-3.0 * dot(offset,offset));
        uint mass = uint(round(64 * lerp(1, center, meter.center)));
        // Undo the view's pre-exposure and compensation for metering. Split
        // bin weights so slow luminance ramps don't produce visible steps.
        float ev = meter.baseline - meter.compensation + log2(max(y,1e-10) / meter.key);
        float index = clamp((ev - minimum) / spacing, 0, float(count-1));
        uint left = min(uint(index), count-2);
        uint upper = uint(round((index - left) * mass));
        InterlockedAdd(tile[left],mass-upper);
        InterlockedAdd(tile[left+1],upper);
    }
    GroupMemoryBarrierWithGroupSync();
    if (tile[lane] > 0) InterlockedAdd(bins[lane],tile[lane]);
}

groupshared float sumEV[256];
[shader("compute")]
[numthreads(256,1,1)]
void adaptCS(uint lane : SV_GroupIndex) {
    uint weight = bins[lane];
    tile[lane] = weight;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 1; stride < count; stride <<= 1) {
        uint add = lane >= stride ? tile[lane-stride] : 0;
        GroupMemoryBarrierWithGroupSync();
        tile[lane] += add;
        GroupMemoryBarrierWithGroupSync();
    }

    float total = float(tile[count-1]);
    float low = total * meter.lowPercentile;
    float high = total * meter.highPercentile;
    float used = max(0, min(high,float(tile[lane])) - max(low,float(tile[lane]-weight)));
    sumEV[lane] = used * (minimum + lane * spacing);
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint halfCount = count/2; halfCount > 0; halfCount >>= 1) {
        if (lane < halfCount) sumEV[lane] += sumEV[lane+halfCount];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) {
        float target = clamp(sumEV[0] / max(1, high-low), meter.lowEV, meter.highEV);
        float ev = target;
        if (meter.reset == 0) {
            float old = previous[0].x;
            // Rate-limited motion in stops, then an exact exponential
            // approach within one stop. Continuous when crossing the join.
            float difference = target-old;
            float distance = abs(difference);
            float travel = meter.dt * (difference > 0 ? meter.speedUp : meter.speedDown);
            float straight = min(travel, max(0,distance-1));
            float remaining = (distance-straight) * exp(-(travel-straight));
            ev = meter.dt == 0 ? old : clamp(target - sign(difference) * remaining, meter.lowEV, meter.highEV);
        }
        if (meter.manual != 0) ev = meter.baseline;
        result[0] = float4(ev, target, exp2(meter.baseline-ev), total);
    }
}
