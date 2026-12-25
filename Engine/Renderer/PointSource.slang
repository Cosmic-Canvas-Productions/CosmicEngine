#pragma once

struct PointSource {
    float4 positionRange;
    float4 intensityRadius;
    uint first, triangles, owner;
    float area;
    float4 normalX, normalY, normalZ, plane, areas;
    uint4 ends;
    uint emitterMaterial;
    float textureScale;
    uint firstPaint, directional; // Parallel lights carry a unit vector to the source and the shadow reach.
    float4 attenuation; // near start/end, far start/end
    float decayStart;
    uint attenuationFlags;
    uint projectionMaterial;
    float projectionScale;
    float4 shadowFog; // occluded light RGB, atmospheric fog weight
};

struct EmitterProjection {
    float4 x, y, z, tail;
    float4 linear;
    float3 diagonal;
    uint firstNode;
    float3 mixed;
    uint endNode;
};

struct LightGrid {
    float4 photometry;
    float4 clusters;
    float4 solar, solarColor, skyColor, skyFrame;
    float4x4 shadow;
    float4 diffuse[9];
    PointSource points[64];
    uint2 masks[32 * 18 * 16];
    float4 medium; // extinction, base height, height falloff, sphere radius
    float4 scatter; // single-scattering albedo and HG anisotropy
    float4 fogCenter;
    float4 film, filmMean, filmRecycle;
    float4 filmDirections[128];
    uint4 moving; // xy = changed lamps, z = bound geometry, w = projected film reflectance (float)
    float4 cameraClip;
    float4 cameraAxis;
    float4 cloudRegion;
    EmitterProjection projections[64];
};
[[vk::binding(2, 1)]] StructuredBuffer<LightGrid> grid;

// IDs are global. A cluster stores one pair of mask words per page.
uint sourceCount() { return uint(grid[0].skyFrame.z); }
uint sourcePages() { return (sourceCount()+63u)>>6; }
PointSource sourceAt(uint index) { return grid[index>>6].points[index&63u]; }
EmitterProjection projectionAt(uint index) { return grid[index>>6].projections[index&63u]; }
uint sourceWord(uint cell,uint word,uint count) {
    if (cell!=0xffffffffu) return grid[word>>1].masks[cell][word&1u];
    // Paths outside the camera frustum can connect to every light.
    uint n=min(32u,count-word*32u);
    return 0xffffffffu>>(32u-n);
}

// A directional source stores the incident vector independent of the
// receiver. Its fourth component limits shadow rays and medium integrals,
// never the support of the light.
float3 toSource(PointSource source, float3 p) {
    return source.directional != 0 ? source.positionRange.xyz : source.positionRange.xyz-p;
}

bool outsideSource(PointSource source, float d2) {
    float range = source.positionRange.w;
    return source.directional == 0 && range > 0 && d2 >= range*range;
}

// Mesh lights have triangle partitions. Other lights use these four
// words for the emission profile written by packEmission().
uint emitterShape(PointSource source) {
    return source.triangles == 0 ? source.ends.x : 0;
}
bool castsShadows(PointSource source) {
    return source.triangles != 0 || source.ends.z == 0;
}

// Tint only the occluded part of the light, before atmospheric attenuation.
float3 shadowResponse(float3 shadowColor, float3 visibility) {
    return visibility+(1-saturate(visibility))*shadowColor;
}

bool usesBarnDoors(PointSource source) {
    return source.triangles==0 && (source.ends.w&1u)!=0;
}

// Direction follows the eye ray. A camera inside the forward cone sees
// the stream head-on. Only the atmospheric branch uses this display flag.
float fogGain(PointSource source,float3 direction) {
    if (source.triangles==0 && (source.ends.w&4u)!=0 &&
        -dot(direction,source.normalX.xyz)>=source.normalY.w) return 0;
    return source.shadowFog.w;
}

// Emit along -l, with local +X to the right and +Y at the top of the
// source image. Mirror and roll are independent of node stretch.
float2 projectionPlane(PointSource source,float3 emitted) {
    float3 right=source.normalZ.xyz;
    return float2(dot(emitted,right),dot(emitted,cross(right,source.normalX.xyz))*source.normalZ.w);
}

[noinline]
float3 projectedIntensity(PointSource source,float3 l,bool medium=false) {
    float3 intensity=source.intensityRadius.rgb;
    if (source.projectionMaterial==0xffffffffu || (!medium && (source.ends.w&2u)!=0)) return intensity;
    float2 xy=projectionPlane(source,-l);
    float forward=-dot(l,source.normalX.xyz);
    float scale=source.projectionScale;
    if (scale>0) {
        if (forward<=0) return 0;
        xy*=scale/forward;
    } else {
        float radial=length(xy);
        xy=radial>0 ? (xy/radial)*(-scale*atan2(radial,forward)) : float2(0,0);
    }
    float2 uv=.5+float2(xy.x,-xy.y);
    uint index=source.projectionMaterial;
    float4 image=materialBase(materials[index].x,float4(uv,uv),0,0,materialExtras(index));
    return intensity*image.rgb*image.a;
}

// The volume and the shell illuminate a receiver at the center.
bool lacksDirection(PointSource source,float d2) {
    return d2 == 0 && emitterShape(source)<2;
}

// KHR_lights_punctual recommends a quartic taper for a finite
// ideal light. With no cutoff only the inverse-square factor applies.
float cutoffWeight(PointSource source,float d) {
    float range = source.positionRange.w;
    if (range == 0 || source.directional != 0) return 1;
    if (source.intensityRadius.w == 0) {
        float t = saturate(d/range);
        return 1-(t*t)*(t*t);
    }
    return 1-smoothstep(.8*range,range,d);
}

float attenuationRamp(float d, float begin, float end) {
    return begin == end ? step(begin,d) : saturate((d-begin)/(end-begin));
}

float attenuationWeight(PointSource source,float d,out float start) {
    float w = 1;
    start = source.decayStart;
    if ((source.attenuationFlags&1) != 0) {
        w *= attenuationRamp(d,source.attenuation.x,source.attenuation.y);
        start = source.attenuation.y;
    }
    if ((source.attenuationFlags&2) != 0)
        w *= 1-attenuationRamp(d,source.attenuation.z,source.attenuation.w);
    return w;
}

// A parallel source has no geometric spreading. Optional distance
// controls are measured along its axis from the authored emitter plane.
float directionalWeight(PointSource source,float3 p) {
    if (source.attenuationFlags == 0 && source.decayStart == 0) return 1;
    float d = dot(source.normalZ.xyz-p,source.positionRange.xyz);
    float start;
    float w = attenuationWeight(source,d,start);
    if (start <= 0 || d <= start || source.ends.y == 1) return w;
    float q = start/d;
    if (source.ends.y == 2) return w*q;
    if (source.ends.y == 3) return w*q*q*q;
    return w*q*q;
}

// The integrators already include inverse-square geometric spreading.
// Convert to the authored exponent, normalized at 1 m when no start
// distance is specified. The near ramp completes before decay begins.
float distanceWeight(PointSource source,float d) {
    float w = cutoffWeight(source,d);
    if (source.triangles != 0 || source.directional != 0) return w;
    float start;
    w *= attenuationWeight(source,d,start);
    d = max(d,source.intensityRadius.w);
    float q = start > 0 ? min(d,start) : 1;
    if (source.ends.y == 0) return w*q*q;
    if (source.ends.y == 1) return w*d*d;
    if (source.ends.y == 2) return w*d*q;
    return d>0 ? w*q*q*(q/d) : 0;
}

// l points *towards* the source. Half the squared chord of the reverse
// ray gives 1-cos(theta) accurately, including very narrow beams.
float spotWeight(PointSource source, float3 l) {
    if (usesBarnDoors(source)) {
        // Four independent half planes. Use sine and cosine directly so
        // signed shutters and 90-degree openings need no tangent singularity.
        float3 emitted=-l;
        float3 axis=source.normalX.xyz;
        float2 xy=projectionPlane(source,emitted);
        float h=xy.x, v=xy.y;
        if (any(float4(-h,h,v,-v)*source.plane>dot(emitted,axis)*source.areas)) return 0;
    }
    // Near the far pole, evaluate the complementary cap to preserve
    // transitions whose two ordinary cap heights both round to two.
    bool wide = source.normalX.w > 1;
    float3 chord = l+(wide ? -source.normalX.xyz : source.normalX.xyz);
    float cap = .5*dot(chord,chord);
    float delta = abs(source.normalY.w)<.5 ? -dot(l,source.normalX.xyz)-source.normalY.w :
                  wide ? cap-source.normalY.z : source.normalX.w-cap;
    if (source.normalY.x == 0) return delta >= 0 ? 1 : 0;
    float x = saturate(delta*source.normalY.x);
    return x*x;
}
