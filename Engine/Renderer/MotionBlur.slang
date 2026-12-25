#include "CameraColor.slang"

struct ShutterPush {
    float4x4 previousFromRay;
    uint2 size;
    float2 jitter;
    float halfTime, limit;
    uint useVelocity, pairs;
    uint2 sourceSize;
    float2 sampleOffset;
    float farClip;
    uint orthographic;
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
    bool sky = depth >= shutter.farClip || depth <= 0;
    if (sky && shutter.orthographic != 0) return 0;
    float2 v;
    if (shutter.useVelocity != 0 && !sky) {
        float2 at = (float2(pixel)+0.5)*float2(shutter.sourceSize)/float2(shutter.size)+shutter.sampleOffset;
        int2 source = clamp(int2(floor(at)),0,int2(shutter.sourceSize)-1);
        v = velocity.Load(int3(source,0)).xy*float2(shutter.size) + shutter.jitter;
    } else {
        float2 uv = (float2(pixel)+0.5)/float2(shutter.size);
        float2 ray = shutter.orthographic != 0 ? float2(depth,1) : float2(1,sky ? 0 : rcp(depth));
        float4 old = mul(shutter.previousFromRay,float4(uv*2-1,ray));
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

// Integrate the center texel and the two half trajectories separately.
// In major-axis pixels the center occupies [-1/2,1/2]. The two tails
// each start at the next texel, so they cannot double count the center.
float3 track(float2 pixel, float4 center, float2 v) {
    float extent = max(abs(v.x),abs(v.y));
    if (extent <= .5) return center.rgb;
    float tail = extent-.5;
    uint n = min(shutter.pairs,uint(ceil(tail)));
    float step = tail/float(n);
    float4 sum = float4(center.rgb,1);
    [loop] for (int i = -int(n); i <= int(n); ++i) {
        if (i == 0) continue;
        float offset = max(1.0,.5+(abs(float(i))-.5)*step);
        float time = sign(float(i))*offset/extent;
        float2 position = pixel+time*v;
        if (any(position < 0) || any(position >= float2(shutter.size))) continue;
        float4 sample = linearImage.SampleLevel(position/float2(shutter.size),0);
        float closer = smoothstep(0.005,0.06,(center.a-sample.a)/max(0.01,center.a));
        float w = step;
        if (closer > 0) {
            float2 other = travel(uint2(position),sample.a);
            w *= 1-closer*smoothstep(0.30,1.30,length(other-v)*abs(time));
        }
        sum += float4(sample.rgb,1)*w;
    }
    return sum.rgb/sum.a;
}

// Clip the source pixel's motion against the destination square over
// shutter time [-1,1]. A stationary component spans the entire interval
// in the same row or column and misses all others.
float4 incoming(int2 index, int2 delta, float depth, float2 v) {
    int2 at = index+delta;
    if (any(at < 0) || any(at >= int2(shutter.size))) return 0;
    float4 source = sensor.Load(int3(at,0));
    float closer = smoothstep(0.005,0.06,(depth-source.a)/max(0.01,depth));
    if (closer <= 0) return 0;
    float2 other = travel(uint2(at),source.a);
    float2 d = select(other < 0,-delta,delta);
    float2 scale = rcp(max(abs(other),1e-5));
    float2 start = (d-.5)*scale, end = (d+.5)*scale;
    float begin = max(-1.0,max(start.x,start.y));
    float stop = min(1.0,min(end.x,end.y));
    if (begin >= stop) return 0;
    float distinct = max(abs(v.x),abs(v.y)) <= .5 ? 1 :
        smoothstep(0.30,1.30,length(other-v)*abs(.5*(begin+stop)));
    return float4(source.rgb,1)*(.5*(stop-begin)*distinct*closer);
}

[shader("fragment")]
float4 motionResolvePS(float4 position : SV_Position) : SV_Target {
    uint2 index = uint2(position.xy);
    float4 center = sensor.Load(int3(index,0));
    if (shutter.halfTime == 0) return center;
    float4 tile = neighborhood.Load(int3(index/16,0));
    if (tile.z < 0.20) return center;
    float2 pixel = float2(index)+.5;
    float2 v = travel(index,center.a);
    float3 rgb = track(pixel,center,v);

    // Visit every cell crossed by the dominant trajectory. Each column
    // spans at most two rows. Test actual source velocity and depth there.
    bool vertical = abs(tile.y) > abs(tile.x);
    float2 line = vertical ? tile.yx : tile.xy;
    float reach = abs(line.x);
    if (reach > .5 && length(tile.xy-v) > .35) {
        float slope = line.y/line.x;
        int n = int(ceil(reach-.5));
        float halfSlope = .5*abs(slope);
        float4 front = 0;
        [loop] for (int i = -n; i <= n; ++i) {
            if (i == 0) continue;
            float y = float(i)*slope;
            int lo = int(floor(y+.5-halfSlope));
            int hi = int(ceil(y-.5+halfSlope));
            int2 a = vertical ? int2(lo,i) : int2(i,lo);
            front += incoming(int2(index),a,center.a,v);
            if (hi > lo) {
                int2 b = vertical ? int2(hi,i) : int2(i,hi);
                front += incoming(int2(index),b,center.a,v);
            }
        }
        if (front.a > 0) rgb = lerp(rgb,front.rgb/front.a,saturate(front.a));
    }
    return float4(cameraColor(rgb),center.a);
}
