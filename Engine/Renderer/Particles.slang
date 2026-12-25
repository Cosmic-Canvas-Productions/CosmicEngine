#include "CameraColor.slang"

// One source record per active emitter. Every live particle is evaluated
// independently from its exact birth index, even after skipped displays.
struct Source {
    uint4 range;       // first slot, burst count, newest serial (low and high)
    float4 time;       // burst age, stream age, stream interval, inverse life
    uint seed;
    uint additive;
    float radius;
    float endRadius;
    float4 extent;     // box half dimensions and isotropic velocity spread
    float4 velocity;   // initial velocity and linear drag coefficient
    float4 acceleration;
    float4 color;
    float4 endColor;
    float4 shape;      // edge, intersection fade, velocity stretch
    float4 rowX;
    float4 rowY;
    float4 rowZ;
};

struct Sprite {
    float4 position; // xyz world position, w radius in metres
    float4 velocity;
    float4 color;
    float4 shape;
};

struct Camera {
    float4x4 projection;
    float4 eye;
    float4 right;
    float4 up;
    uint emitters;
    uint particles;
    float exposure;
    float gain;
};
[[vk::push_constant]] ConstantBuffer<Camera> camera;
[[vk::binding(0,0)]] StructuredBuffer<Source> sources;
[[vk::binding(1,0)]] RWStructuredBuffer<Sprite> outputSprites;
[[vk::binding(2,0)]] StructuredBuffer<Sprite> sprites;
[[vk::binding(3,0)]] Texture2D<float4> sensor;
[[vk::binding(4,0)]] Texture2D<float4> layer;

uint scramble(uint v) {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    return v ^ (v >> 16);
}
float random01(inout uint state) {
    state += 0x9e3779b9u;
    return float(scramble(state)>>8)*(1.0/16777216.0);
}

float3 world(Source s, float3 p, float w) {
    float4 q=float4(p,w);
    return float3(dot(s.rowX,q),dot(s.rowY,q),dot(s.rowZ,q));
}

[shader("compute")]
[numthreads(64,1,1)]
void particleMotionCS(uint3 id : SV_DispatchThreadID) {
    uint i=id.x;
    if (i>=camera.particles) return;
    uint lo=0, hi=camera.emitters;
    while (lo+1<hi) {
        uint mid=(lo+hi)>>1;
        if (sources[mid].range.x<=i) lo=mid;
        else hi=mid;
    }
    Source s=sources[lo];
    uint j=i-s.range.x;
    bool burst=j<s.range.y;
    uint offset=j-s.range.y;
    uint serial=burst ? j : s.range.z-offset;
    uint upper=burst ? 0u : s.range.w-uint(s.range.z<offset);
    uint seed=scramble(s.seed ^ scramble(serial) ^ scramble(upper+0x9e3779b9u) ^ (burst ? 0x5234be2bu : 0u));
    float t=burst ? s.time.x : s.time.y+float(offset)*s.time.z;
    float life=saturate(t*s.time.w);

    float3 box;
    box.x=random01(seed);
    box.y=random01(seed);
    box.z=random01(seed);
    float azimuth=6.28318530718*random01(seed);
    float z=2*random01(seed)-1;
    float radial=sqrt(max(0,1-z*z));
    float3 jitter=float3(radial*cos(azimuth),radial*sin(azimuth),z)*pow(random01(seed),1.0/3.0);
    float3 p=(box*2-1)*s.extent.xyz;
    float3 v=s.velocity.xyz+s.extent.w*jitter;

    // Closed-form solution of p'' = acceleration - drag * p'. Use the
    // series near zero drag to avoid cancellation in the double integral.
    float drag=s.velocity.w;
    float d=drag*t;
    float e=exp(-d);
    float a,b;
    if (d<0.05) {
        a=t*(1+d*(-0.5+d*(1.0/6.0-d/24.0)));
        b=t*t*(0.5+d*(-1.0/6.0+d*(1.0/24.0-d/120.0)));
    } else {
        a=(1-e)/drag;
        b=(t-a)/drag;
    }
    Sprite result;
    result.position=float4(world(s,p+v*a+s.acceleration.xyz*b,1),lerp(s.radius,s.endRadius,life));
    result.velocity=float4(world(s,v*e+s.acceleration.xyz*a,0),0);
    result.color=lerp(s.color,s.endColor,life);
    result.shape=float4(s.shape.xyz,float(s.additive));
    outputSprites[i]=result;
}

struct Billboard {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float4 color : TEXCOORD1;
    nointerpolation float4 shape : TEXCOORD2; // edge, depth fade, half-length/radius, additive
    nointerpolation float depth : TEXCOORD3;
};

[shader("vertex")]
Billboard particleVS(uint vertex : SV_VulkanVertexID, uint index : SV_VulkanInstanceID) {
    Sprite s=sprites[index];
    float3 right=camera.right.xyz, up=camera.up.xyz;
    float2 projected=float2(dot(right,s.velocity.xyz),dot(up,s.velocity.xyz));
    float speed=length(projected);
    float2 direction=speed>1e-6 ? projected/speed : float2(1,0);
    float2 tangent=float2(-direction.y,direction.x);
    float radius=s.position.w;
    float trail=speed*s.shape.z*0.5;
    float2 corner=float2((vertex&1)*2.0-1.0,(vertex>>1)*2.0-1.0);
    float2 offset=direction*(corner.x*(radius+trail)-trail)+tangent*corner.y*radius;
    float3 center=s.position.xyz;
    Billboard o;
    o.position=mul(camera.projection,float4(center+right*offset.x+up*offset.y,1));
    float ratio=trail/max(radius,1e-12);
    o.uv=corner*float2(1+ratio,1);
    o.shape=float4(s.shape.xy,ratio,s.shape.w);
    o.color=s.color;
    o.depth=dot(center-camera.eye.xyz,cross(up,right));
    return o;
}

// Integrate a homogeneous mixture of particles in the pixel. Sum each
// particle's extinction and spectral emission, then solve transmission
// once. An additive sprite contributes emission without extinction.
[shader("fragment")]
float4 particlePS(Billboard input) : SV_Target {
    float2 q=float2(max(0,abs(input.uv.x)-input.shape.z),input.uv.y);
    float r=length(q);
    float edge=max(input.shape.x,max(fwidth(r),0.0001));
    float opacity=saturate(input.color.a)*(1-smoothstep(1-min(edge,1.0),1.0,r));
    float delta=sensor.Load(int3(input.position.xy,0)).a-input.depth;
    if (delta<=0 || opacity<=0) discard;
    if (input.shape.y>0) opacity*=saturate(delta/input.shape.y);
    bool additive=input.shape.w>0;
    float mass=additive ? 0 : -log(max(1-opacity,1e-5));
    float3 energy=input.color.rgb*(additive ? opacity : mass)*camera.exposure;
    float densityGain=wideCamera!=0 || camera.particles<=4096 ? 1.0 : 1.0/64.0;
    return float4(energy*camera.gain,mass*densityGain);
}

[shader("fragment")]
float4 particleResolvePS(float4 position : SV_Position) : SV_Target {
    int3 point=int3(position.xy,0);
    float4 original=sensor.Load(point);
    float4 mixture=layer.Load(point);
    mixture.rgb/=camera.gain;
    if (wideCamera==0 && camera.particles>4096) mixture.a*=64;
    float transmission=exp(-mixture.a);
    float integral=mixture.a<0.001 ? 1-0.5*mixture.a : (1-transmission)/mixture.a;
    return float4(cameraColor(original.rgb*transmission+mixture.rgb*integral),original.a);
}
