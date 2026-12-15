#pragma once
#include "Sampling.slang"

// PDFs are with respect to solid angle. Photometric units stay absolute
// during transport. Camera gain belongs only at the end of the sensor path.
float solarDensity() { return rcp(2 * pi * sourceCap()); }

struct SkyEntry {
    float threshold;
    uint alternate;
    float density;
    uint reserved;
};
[[vk::binding(2, 3)]] StructuredBuffer<SkyEntry> skyTable;

// The generated atmosphere changes with the source. Sample the full
// sphere, upper hemisphere and a solar aureole proposal with known density.
// The same mixture enters MIS on environment escapes from the other lobes.
float atmosphericDensity(float3 d) {
    return 0.25/(4*pi) + (d.y >= 0 ? 0.5/(2*pi) : 0) + 0.25*hgPhase(dot(d,solarAxis()),0.82);
}

float3 sampleSky(float2 selection, float2 uv, out float pdf) {
    if (atmosphereEnabled()) {
        float3 direction;
        if (selection.x < 0.25) direction = samplePhase(solarAxis(),0.82,uv);
        else {
            float y = selection.x < 0.75 ? uv.x : uv.x*2-1;
            float radius = sqrt(max(0,1-y*y));
            direction = float3(cos(2*pi*uv.y)*radius,y,sin(2*pi*uv.y)*radius);
        }
        pdf = atmosphericDensity(direction);
        return direction;
    }
    uint index = uint(selection.x * 32768);
    SkyEntry cell = skyTable[index];
    if (selection.y >= cell.threshold) index = cell.alternate;
    pdf = skyTable[index].density;
    float y = 1 - (float(index >> 8) + uv.y) / 64;
    float phi = 2 * pi * (float(index & 255) + uv.x) / 256;
    float r = sqrt(max(1 - y * y, 0));
    return rotateSky(float3(r * cos(phi), y, r * sin(phi)), 1);
}

float skyDensity(float3 d) {
    if (atmosphereEnabled()) return atmosphericDensity(d);
    d = rotateSky(d, -1);
    float u = frac(atan2(d.z, d.x) / (2 * pi));
    uint x = min(uint(u * 256), 255u);
    uint y = min(uint(64 * saturate(0.5 - 0.5 * d.y) * 2), 127u);
    return skyTable[y * 256 + x].density;
}

float3 skyValue(float3 d) {
    return skyLookup(d, 0) * grid[0].photometry.y;
}

float powerWeight(float a, float b) {
    if (a <= 0) return 0;
    float ratio = b/a;
    return rcp(1+ratio*ratio);
}

float3 environmentValue(float3 origin, float3 d, float pdf) {
    if (pdf == 0) return visibleSky(d) * grid[0].photometry.y + diskRadiance(origin,d);
    float3 value = skyValue(d) * powerWeight(pdf, skyDensity(d));
    return value + diskRadiance(origin,d) * powerWeight(pdf, solarDensity());
}

float3 sampleDaylight(float3 p, float3 face, SurfaceBRDF s, float2 chance, inout SampleSequence rng) {
    float3 total = 0;
    float3 l = capDirection(solarAxis(), sourceCap(), nextPair(rng));
    float sunLux = grid[0].photometry.x*weatherTransmission(p);
    if (sunLux > 0 && sideMatches(s,face,l)) {
        sunLux *= beamVisibility(rayStart(p,incidentFace(face,l)),l,150);
        float weight = powerWeight(solarDensity(), scatterDensity(s, l, chance)) * pathBeam(p,l,150);
        total = evaluateDirect(s, l) * solarTint() * (weight * sunLux * (2 * sourceCap() / (sourceSine() * sourceSine())));
    }
    float pdf;
    float2 selection = nextPair(rng);
    l = sampleSky(selection, nextPair(rng), pdf);
    if (grid[0].photometry.y > 0 && sideMatches(s,face,l)) {
        float tr = beamVisibility(rayStart(p,incidentFace(face,l)),l,150);
        float weight = tr * powerWeight(pdf, scatterDensity(s, l, chance)) * pathBeam(p,l,150);
        total += evaluateDirect(s, l) * skyValue(l) * (weight / pdf);
    }
    return total;
}

float3 sampleLamps(float3 p, float3 face, SurfaceBRDF s, float2 chance, uint count, inout SampleSequence rng) {
    float3 total = 0;
    // A terminal vertex has no continuing BSDF ray to balance the
    // area PDF. Give it a dedicated direction for close mesh lights.
    NearEmitters nearby = (NearEmitters)0;
    // The light grid is camera-relative. Off-camera paths may visit any source.
    for (uint i = 0; i < count; ++i) {
        PointSource light = grid[0].points[i];
        float3 delta = light.positionRange.xyz - p;
        float range = light.positionRange.w;
        float d2 = dot(delta, delta);
        if (chance.x < 0 && nearEmitter(light,p)) {
            nearby.includeLight(i,light);
            continue;
        }
        if (d2 >= range * range || d2 < 1e-10 || !any(light.intensityRadius.rgb > 0)) continue;
        if (meshSource(light)) {
            MeshSample m = sampleEmitter(light,p,nextPair(rng));
            if (m.pdf <= 0 || !sideMatches(s,face,m.direction)) continue;
            if (!emitterVisible(rayStart(p,incidentFace(face,m.direction)),m)) continue;
            float mis = powerWeight(m.pdf,scatterDensity(s,m.direction,chance));
            total += m.light*evaluateDirect(s,m.direction)*(mis*pathBeam(p,m.direction,m.reach));
            continue;
        }
        float radius = light.intensityRadius.w;
        float d = sqrt(d2);
        float sinSquared = min(1.0, radius * radius / d2);
        float cap = sinSquared / (1 + sqrt(1 - sinSquared));
        float3 l = capDirection(delta / d, cap, nextPair(rng));
        if (!sideMatches(s,face,l)) continue;
        float3 origin = rayStart(p,incidentFace(face,l));
        float projected = dot(delta, l);
        float3 radial = cross(delta, l);
        float nearDistance = projected - sqrt(max(0, radius * radius - dot(radial, radial)));
        float visibility = beamVisibility(origin,l,nearDistance);
        if (visibility <= 0) continue;
        float fade = 1 - smoothstep(range * 0.8, range, d);
        // I / (pi r^2) integrated over the subtended solid angle.
        float gain = 2 * fade * visibility / ((2 - cap) * max(radius * radius, d2));
        gain *= angularPower(light,l);
        total += evaluateDirect(s, l) * light.intensityRadius.rgb * (gain * pathBeam(origin,l,max(0,nearDistance)));
    }
    return total + gatherNearby(s,p,face,nearby,uint2(rng.stream,32779u),rng.index,1,false);
}
