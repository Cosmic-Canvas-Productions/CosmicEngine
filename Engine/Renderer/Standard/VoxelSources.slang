#pragma once
#include "Sampling.slang"
#include "EmitterShapes.slang"

// Approximate a distant emissive mesh by the projected area of its
// directional groups. Ungrouped triangles contribute isotropically.
float emissionPattern(PointSource lamp, float3 direction, float inverseDistance) {
    if (lamp.triangles == 0) return lamp.normalX.w > 0 ? spotWeight(lamp,direction) : 1;
    if (lamp.ends.x == 0) return 1;
    float4 faces = lamp.plane*inverseDistance -
        (direction.x*lamp.normalX+direction.y*lamp.normalY+direction.z*lamp.normalZ);
    return min(4,(4*dot(max(faces,0),float4(1))+lamp.areas.w)/lamp.area);
}

// The field includes off-camera occluders and emitters. Stop at the
// source radius and leave the receiver on the front side of its cell.
bool visibleLamp(float3 start, PointSource lamp, float margin = 0) {
    if (!castsShadows(lamp)) return true;
    float3 scale = build.scale.xyz;
    float3 delta = lamp.directional != 0 ? lamp.positionRange.xyz*(lamp.positionRange.w*scale)
                                         : (lamp.positionRange.xyz-build.origin.xyz)*scale-start;
    float distance = length(delta/scale);
    float count = max(abs(delta.x),max(abs(delta.y),abs(delta.z)));
    float end = min(float(voxelSide),count*(1-lamp.intensityRadius.w/max(distance,1e-5))-margin);
    float3 step = delta/max(count,1);
    [loop] for (float i = .5; i < end; i += 1) {
        float3 v = start + step*i;
        if (any(v < 0) || any(v >= voxelSide)) break;
        if (field[voxelIndex(uint3(v))] != 0) return false;
    }
    return true;
}

// The surface hit can lie outside the camera's cluster grid. Draw one
// connection from all lights weighted by incident diffuse illuminance,
// keeping the random choices fixed in world space across camera motion.
float3 voxelLamps(float3 p, float3 n, uint seed) {
    float sum = 0;
    uint selected = 0;
    float3 endpoint = 0;
    float3 tint = 0;
    float3 cell = 1/build.scale.xyz;
    float footprint = .25*dot(cell,cell);
    [loop] for (uint i = 0; i < sourceCount(); ++i) {
        PointSource lamp = sourceAt(i);
        float3 delta = toSource(lamp,p);
        float d2 = dot(delta,delta);
        if (outsideSource(lamp,d2) || lacksDirection(lamp,d2)) continue;
        float3 intensity = lamp.projectionMaterial==0xffffffffu ? lamp.intensityRadius.rgb :
                            projectedIntensity(lamp,delta*rsqrt(d2));
        float amount = dot(intensity,float3(.2126,.7152,.0722));
        float w;
        if (emitterShape(lamp)!=0) {
            uint key = seed+i;
            float2 uv = float2(uint2(hash32(key^0x763a8367),hash32(key^0xf1980ac3))>>8)/16777216.0;
            SphereSample q = sampleExtended(lamp,delta,d2,uv);
            w = amount*q.gain*saturate(dot(n,q.direction));
            delta = q.direction*q.reach;
        } else {
            float cosine = dot(n,delta);
            if (cosine <= 0) continue;
            float inv = rsqrt(d2);
            float edge = distanceWeight(lamp,d2*inv);
            float radius = lamp.intensityRadius.w;
            float falloff = lamp.directional != 0 ? directionalWeight(lamp,p) : edge/max(max(d2,footprint),radius*radius);
            w = amount*cosine*inv*falloff*emissionPattern(lamp,delta*inv,inv);
        }
        sum += w;
        if (float(hash32(seed+i)>>8)*(1.0/16777216.0)*sum < w) {
            selected = i;
            endpoint = p+delta;
            tint = intensity/amount;
        }
    }
    if (!(sum > 0) || !isfinite(sum)) return 0;
    float3 start = (p-build.origin.xyz)*build.scale.xyz + normalize(n*build.scale.xyz)*1.25;
    PointSource candidate = sourceAt(selected);
    if (emitterShape(candidate)!=0) {
        candidate.positionRange.xyz = endpoint;
        candidate.intensityRadius.w = 0;
    }
    float3 visibility=visibleLamp(start,candidate) ? float3(1) : candidate.shadowFog.rgb;
    return min(tint*sum*visibility,1e6);
}
