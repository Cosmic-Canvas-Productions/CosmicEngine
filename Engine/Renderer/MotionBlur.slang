#include "CameraColor.slang"

struct ShutterPush {
    float4x4 previousFromRay;
    uint2 size;
    float2 jitter;
    float halfTime, limit;
    uint useVelocity, pairs;
    uint2 sourceSize;
    float2 sampleOffset;
};
[[vk::push_constant]] ConstantBuffer<ShutterPush> shutter;
[[vk::binding(0,0)]] Texture2D<float4> sensor;
[[vk::binding(1,0)]] Texture2D<float4> velocity;
[[vk::binding(2,0)]] Texture2D<float4> tiles;
[[vk::binding(3,0)]] Texture2D<float4> neighborhood;
[[vk::binding(4,0)]] Sampler2D<float4> linearImage;

// Displacement from the exposure midpoint to its opening. Opaque samples
// can include instance motion. Infinite rays rotate but never translate.
float2 travel(uint2 pixel, float depth) {
    bool sky = depth >= 149.99 || depth <= 0;
    float2 v;
    if (shutter.useVelocity != 0 && !sky) {
        float2 at = (float2(pixel)+0.5)*float2(shutter.sourceSize)/float2(shutter.size)+shutter.sampleOffset;
        int2 source = clamp(int2(floor(at)),0,int2(shutter.sourceSize)-1);
        v = velocity.Load(int3(source,0)).xy*float2(shutter.size) + shutter.jitter;
    } else {
        float2 uv = (float2(pixel)+0.5)/float2(shutter.size);
        float4 old = mul(shutter.previousFromRay,float4(uv*2-1,1,sky ? 0 : rcp(depth)));
        if (old.w < 1e-4) return 0;
        v = (0.5*old.xy/old.w + (0.5-uv))*float2(shutter.size);
    }
    v *= shutter.halfTime;
    return v*min(1.0,shutter.limit*rsqrt(max(1e-8,dot(v,v))));
}

// Record the fastest source and the minimum speed in each tile. Motion
// estimates include depth discontinuities even at sub-tile silhouettes.
[shader("fragment")]
float4 motionBoundsPS(float2 uv : TEXCOORD0) : SV_Target {
    if (shutter.halfTime == 0) return 0;
    uint2 origin = uint2(uv*float2((shutter.size+15)/16))*16;
    float2 best = 0;
    float fastest = 0, slowest = 1e8;
    [loop] for (uint j = 0; j < 16; ++j) {
        [unroll] for (uint i = 0; i < 16; ++i) {
            uint2 index = min(origin+uint2(i,j),shutter.size-1);
            float2 d = travel(index,sensor.Load(int3(index,0)).a);
            float speed = dot(d,d);
            slowest = min(slowest,speed);
            if (speed > fastest) {
                best = d;
                fastest = speed;
            }
        }
    }
    return float4(best,sqrt(fastest),sqrt(slowest));
}

[shader("fragment")]
float4 motionDilatePS(float2 uv : TEXCOORD0) : SV_Target {
    if (shutter.halfTime == 0) return 0;
    int2 grid = int2((shutter.size+15)/16);
    int2 tile = int2(uv*grid);
    float4 dominant = tiles.Load(int3(tile,0));
    int limit = int(ceil(shutter.limit/16));
    [loop] for (int j = -limit; j <= limit; ++j) {
        [loop] for (int i = -limit; i <= limit; ++i) {
            int2 q = tile + int2(i,j);
            if (any(q < 0) || any(q >= grid)) continue;
            float4 candidate = tiles.Load(int3(q,0));
            if (candidate.z < 0.25) continue;
            float2 axis = candidate.xy/candidate.z;
            float2 offset = float2(i,j)*16;
            // Closest approach of the swept neighbor to this tile.
            float t = clamp(dot(axis,offset),-candidate.z,candidate.z);
            if (any(abs(offset-axis*t) > 16.5)) continue;
            dominant.w = min(dominant.w,candidate.w);
            if (candidate.z > dominant.z) dominant.xyz = candidate.xyz;
        }
    }
    return dominant;
}

// Integrate a centered shutter along the local trajectory. Taps crossing
// onto a nearer object moving along an unrelated path are not a valid
// continuation of the receiver. Handle such occluders separately below.
float3 track(float2 pixel, float4 center, float2 v, float speed) {
    if (speed < 0.20) return center.rgb;
    uint n = min(shutter.pairs,uint(ceil(speed)));
    float2 step = v/(float(n)+0.5);
    float4 sum = float4(center.rgb,1);
    [loop] for (int i = -int(n); i <= int(n); ++i) {
        if (i == 0) continue;
        float2 position = pixel+float(i)*step;
        if (any(position < 0) || any(position >= float2(shutter.size))) continue;
        float4 sample = linearImage.SampleLevel(position/float2(shutter.size),0);
        float closer = smoothstep(0.005,0.06,(center.a-sample.a)/max(0.01,center.a));
        float w = 1;
        if (closer > 0) {
            float2 other = travel(uint2(position),sample.a);
            float agreement = length(other-v)*abs(float(i))/(float(n)+0.5);
            w -= closer*smoothstep(0.30,1.30,agreement);
        }
        sum += float4(sample.rgb,1)*w;
    }
    return sum.rgb/sum.a;
}

[shader("fragment")]
float4 motionResolvePS(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    uint2 index = uint2(position.xy);
    float4 center = sensor.Load(int3(index,0));
    if (shutter.halfTime == 0) return center;
    float4 tile = neighborhood.Load(int3(index/16,0));
    if (tile.z < 0.20) return center;
    float2 pixel = uv*float2(shutter.size);
    float2 v = travel(index,center.a);
    float speed = length(v);
    float3 rgb = track(pixel,center,v,speed);

    // Probe the second motion direction only when a distinct moving
    // foreground could enter the shutter. A sample must both reach the
    // receiver and pass it in the perpendicular direction.
    float2 axis = tile.xy/max(tile.z,1e-5);
    float variance = max(tile.z-tile.w,length(tile.xy-v));
    if (variance > 0.35 && tile.z > 0.5 && length(tile.xy-v) > 0.35) {
        uint n = min(shutter.pairs,uint(ceil(tile.z)));
        float step = tile.z/(float(n)+0.5);
        float4 front = 0;
        [loop] for (int i = -int(n); i <= int(n); ++i) {
            if (i == 0) continue;
            float2 offset = float(i)*step*axis;
            float2 point = pixel+offset;
            if (any(point < 0) || any(point >= float2(shutter.size))) continue;
            float4 source = sensor.Load(int3(uint2(point),0));
            float closer = smoothstep(0.005,0.06,(center.a-source.a)/max(0.01,center.a));
            if (closer <= 0) continue;
            float2 other = travel(uint2(point),source.a);
            float radius = length(other);
            float sideways = abs(dot(offset,float2(other.y,-other.x)))/max(0.01,radius);
            float reaches = saturate(radius+0.5-abs(float(i)*step))*(1-smoothstep(0.35,1.6,sideways));
            float distinct = smoothstep(0.25,1.25,length(other-v)*abs(float(i)*step)/max(0.5,radius));
            float w = closer*reaches*distinct*step/max(1.0,2*radius);
            front += float4(source.rgb,1)*w;
        }
        if (front.a > 0) rgb = lerp(rgb,front.rgb/front.a,saturate(front.a));
    }
    return float4(cameraColor(rgb),center.a);
}
