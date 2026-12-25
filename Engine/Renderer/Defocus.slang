#include "CameraColor.slang"

[[vk::binding(0,0)]] Texture2D<float4> sensor;
[[vk::binding(1,0)]] Sampler2D<float4> foreground;
[[vk::binding(2,0)]] Sampler2D<float4> background;
[[vk::binding(3,0)]] Texture2D<float4> boundsImage;

struct DefocusPush {
    uint2 size;
    float2 texel;           // reciprocal layer dimensions
    float scale;            // full-resolution pixels per layer pixel
    float pupilScale;       // pupil radius times image distance in full-resolution pixels
    float focusPower;       // diopters
    float limit;            // maximum equal-area radius in full-resolution pixels
    float2 stretch;         // determinant one
    float vertexRadius;     // regular polygon circumradius for a unit-area-equivalent disk
    float invApothem;
    float rotation, sectors;
    float side;
    uint block;
    float4 interval;
    float farClip;
    uint orthographic;
};
[[vk::push_constant]] ConstantBuffer<DefocusPush> lens;

float blurRadius(float depth) {
    // The sample uses linear camera-space z in alpha, with the far
    // distance reserved for directions at infinity.
    if (lens.orthographic != 0)
        return clamp(lens.pupilScale*(depth*lens.focusPower-1),-lens.limit,lens.limit);
    float power = depth > 0 && depth < lens.farClip ? rcp(depth) : 0;
    return clamp(lens.pupilScale*(lens.focusPower-power),-lens.limit,lens.limit);
}

float amount(float radius) {
    return smoothstep(0.55,1.30*lens.scale,radius);
}

// The largest source group covers sixteen input pixels on each axis.
// One signed interval per aligned tile can cull whole groups on either
// side of focus, even at a discontinuity. Round the FP16 limits out.
[shader("fragment")]
float4 defocusBoundsPS(float2 uv : TEXCOORD0) : SV_Target {
    uint2 origin = uint2(uv*float2((lens.size+15)/16))*16;
    float2 bounds = float2(1e6,-1e6);
    float peak = 0, power = 0;
    [loop] for (uint j = 0; j < 16; ++j) {
        [unroll] for (uint i = 0; i < 16; ++i) {
            uint2 index = min(origin+uint2(i,j),lens.size-1);
            float4 sample = sensor.Load(int3(index,0));
            float c = blurRadius(sample.a)/lens.scale;
            float y = dot(sample.rgb,float3(0.2126,0.7152,0.0722));
            power += y;
            peak = max(peak,y);
            bounds.x = min(bounds.x,c);
            bounds.y = max(bounds.y,c);
        }
    }
    // A subpixel glint can carry nearly the whole signal. Retain the
    // medium band on tiles where such a source dominates. The smooth
    // reduction prevents abrupt switches as the light moves.
    float density = 1-smoothstep(22,80,peak/(power/256 + 0.003));
    return float4(bounds+float2(-0.05,0.05),density,0);
}

float band(float r, float d) { return min(r,max(4.5,r*d)); }

struct Sprite {
    float4 position : SV_Position;
    float2 offset : TEXCOORD0;
    nointerpolation float4 flux : TEXCOORD1;
    nointerpolation float2 shape : TEXCOORD2;
};

// Split a source's energy continuously between adjacent approximation scales.
// Small disks retain the fine source positions. In large disks neighboring
// pixels share a primitive and the centroid tracks bright subpixel lights.
[shader("vertex")]
Sprite defocusVS(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) {
    uint count = (lens.size.x + lens.block - 1)/lens.block;
    uint2 origin = uint2(instance%count,instance/count)*lens.block;
    Sprite result = (Sprite)0;
    result.position = float4(-2,-2,0,1);
    float3 tile = boundsImage.Load(int3(origin/16,0)).xyz;
    float2 range = tile.xy;
    if (lens.side < 0) range = -range.yx;
    if (band(range.y,tile.z) <= lens.interval.x || band(range.x,tile.z) >= lens.interval.w) return result;
    float4 total = 0;
    float maxEnergy = 0;
    float3 centroid = 0;
    float mass = 0;
    [loop] for (uint j = 0; j < lens.block; ++j) {
        [loop] for (uint i = 0; i < lens.block; ++i) {
            uint2 index = origin+uint2(i,j);
            if (any(index >= lens.size)) continue;
            float4 sample = sensor.Load(int3(index,0));
            float radius = lens.side*blurRadius(sample.a);
            float r = band(radius/lens.scale,tile.z);
            float w = smoothstep(lens.interval.x,lens.interval.y,r)*
                      (1-smoothstep(lens.interval.z,lens.interval.w,r));
            float luminance = dot(sample.rgb,float3(0.2126,0.7152,0.0722));
            float energy = w*(luminance + 0.02);
            mass += energy;
            maxEnergy = max(maxEnergy,energy);
            centroid += float3(float2(index)+0.5,radius)*energy;
            total += float4(sample.rgb,1)*w;
        }
    }

    if (mass < 1e-10) return result;
    centroid /= mass*lens.scale;
    float radius = max(0.67,centroid.z);
    // A single bright point keeps a sharp iris edge. Uniform patches
    // need a wider ramp to integrate the extent of the merged sources.
    float edge = max(1.0,0.78*sqrt(mass/maxEnergy)/lens.scale);
    float2 halfExtent = (radius+edge*0.5)*lens.vertexRadius*lens.stretch;
    float2 corner = float2(vertex & 1, (vertex >> 1) & 1)*2-1;
    float2 offset = halfExtent*corner;
    float2 clip = (centroid.xy+offset)*lens.texel*2 - 1;
    result.position = float4(clip,0,1);
    result.offset = lens.side*offset/lens.stretch;
    result.shape = float2(radius,edge);
    // Area of a unit disk with a linear edge ramp. Polygonal pupils
    // are scaled to the same area. Each group represents block² samples.
    float area = 3.141592654*(radius*radius+edge*edge/12);
    result.flux = total/(lens.scale*lens.scale*area);
    return result;
}

float irisDistance(float2 p) {
    float radius = length(p);
    if (lens.sectors > 0 && radius > 0.00001) {
        float angle = atan2(p.y,p.x)-lens.rotation;
        float turn = frac(angle*lens.sectors)-0.5;
        radius *= cos(turn/lens.sectors)*lens.invApothem;
    }
    return radius;
}

[shader("fragment")]
float4 defocusPS(Sprite sprite) : SV_Target {
    float d = irisDistance(sprite.offset);
    float radius = sprite.shape.x;
    float edge = sprite.shape.y;
    float weight = saturate((radius-d)/edge + 0.5);
    if (weight <= 0) discard;
    if (lens.side > 0) {
        // A far disk cannot shine across a closer, sharper object. Behind
        // a defocused foreground retain the full background for the fill.
        uint2 dst = min(uint2(sprite.position.xy*lens.scale),lens.size-1);
        float dest = blurRadius(sensor.Load(int3(dst,0)).a)/lens.scale;
        if (dest >= 0) weight = min(weight,saturate((dest-d)/edge + 0.5));
    }
    return sprite.flux*weight;
}

// A foreground silhouette hides part of the world in the pinhole image.
// Estimate that missing radiance from the exposed side of the silhouette.
// At a completely covered pixel keep the foreground opaque.
float3 behind(uint2 pixel, float radius, float3 fallback) {
    float4 fill = 0;
    float2 delta = float2(1,0);
    [unroll] for (int i = 0; i < 24; ++i) {
        float t = (i+0.5)/24.0;
        float2 offset = lens.stretch*delta*(1.5+abs(radius)*sqrt(t));
        int2 test = int2(round(float2(pixel)+offset));
        delta = float2(-0.737368879*delta.x-0.675490294*delta.y,
                        0.675490294*delta.x-0.737368879*delta.y);
        if (any(test < 0) || any(test >= int2(lens.size))) continue;
        float4 other = sensor.Load(int3(test,0));
        float c = blurRadius(other.a);
        float w = smoothstep(0.15,0.7,(c-radius)/max(1.0,abs(radius)));
        w *= rcp(0.15+t);
        float4 layer = background.SampleLevel((float2(test)+0.5)*lens.texel/lens.scale,0);
        float3 color = layer.a > 0.005 ? lerp(other.rgb,layer.rgb/layer.a,amount(c)) : other.rgb;
        fill += float4(color,1)*w;
    }
    return fill.a > 0 ? fill.rgb/fill.a : fallback;
}

[shader("fragment")]
float4 defocusResolvePS(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    uint2 index = uint2(position.xy);
    float4 sharp = sensor.Load(int3(index,0));
    float c = blurRadius(sharp.a);
    float2 coords = uv*float2(lens.size)*lens.texel/lens.scale;
    float4 front = foreground.SampleLevel(coords,0);
    float4 back = background.SampleLevel(coords,0);
    float3 under = sharp.rgb;
    if (back.a > 0.00001)
        under = lerp(under,back.rgb/back.a,amount(c));
    if (front.a > 0.00001) {
        float3 top = front.rgb/front.a;
        float coverage = saturate(front.a);
        if (c < -0.55 && coverage < 0.995) {
            float3 fill = top;
            if (back.a < 0.35) fill = behind(index,c,top);
            if (back.a > 0.00001) fill = lerp(fill,back.rgb/back.a,smoothstep(0,0.35,back.a));
            under = lerp(under,fill,amount(-c));
        }
        under = lerp(under,top,coverage);
    }
    return float4(cameraColor(under),sharp.a);
}
