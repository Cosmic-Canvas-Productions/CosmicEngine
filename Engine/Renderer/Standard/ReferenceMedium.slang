#pragma once
#include "Medium.slang"

// Analog free flight. The camera, all indirect segments and shadow rays
// see the same bounded height layer. Sampling extinction accounts for
// transmittance in the survival probability rather than an extra weight.
bool sampleInteraction(float3 p, float3 direction, float maximum, inout SampleSequence rng, out float distance) {
    distance = 0;
    float4 medium = grid[0].medium;
    if (medium.x <= 0) return false;
    float2 interval = volumeInterval(p, direction, maximum, grid[0].fogCenter.xyz, medium.w);
    float s = interval.y - interval.x;
    if (s <= 0) return false;
    float2 y = p.y + interval * direction.y;
    float tau = thickness(y.x, y.y, s, medium);
    float optical = -log(1 - nextPair(rng).x);
    if (optical >= tau) return false;
    if (medium.z == 0 || max(y.x, y.y) <= medium.y) {
        distance = interval.x + optical / medium.x;
    } else {
        // Monotone inversion works even when the segment crosses the base
        // or is nearly horizontal. Stop below the scene's ray offset.
        float lo = 0, hi = s;
        for (int i = 0; i < 19; ++i) {
            float midpoint = 0.5 * (lo + hi);
            float test = thickness(y.x, y.x + midpoint * direction.y, midpoint, medium);
            if (test < optical) lo = midpoint;
            else hi = midpoint;
        }
        distance = interval.x + (lo + hi) * 0.5;
    }
    return true;
}

float3 directMedium(float3 p, float3 ray, bool continuation, inout SampleSequence rng) {
    float3 result = 0;
    float g = grid[0].scatter.w;
    float3 l = capDirection(solarAxis(), sourceCap(), nextPair(rng));
    if (grid[0].photometry.x > 0) {
        float phase = hgPhase(dot(ray,l), g);
        float mis = continuation ? powerWeight(solarDensity(), phase) : 1;
        float lux = grid[0].photometry.x * weatherTransmission(p) * (2 * sourceCap() / (sourceSine() * sourceSine()));
        result += solarTint() * (phase * lux * mis * beamVisibility(p,l,150) * pathBeam(p,l,150));
    }
    float pdf;
    float2 choice = nextPair(rng);
    l = sampleSky(choice, nextPair(rng), pdf);
    if (grid[0].photometry.y > 0) {
        float phase = hgPhase(dot(ray,l), g);
        float mis = continuation ? powerWeight(pdf, phase) : 1;
        result += skyValue(l) * (phase * mis * beamVisibility(p,l,150) * pathBeam(p,l,150) / pdf);
    }
    NearEmitters nearby = (NearEmitters)0;
    for (uint i = 0; i < camera.pointCount; ++i) {
        PointSource source = grid[0].points[i];
        if (!continuation && nearEmitter(source,p)) {
            nearby.includeLight(i,source);
            continue;
        }
        float3 delta = source.positionRange.xyz - p;
        float d2 = dot(delta,delta), range = source.positionRange.w;
        if (d2 >= range*range || d2 < 1e-10 || !any(source.intensityRadius.rgb > 0)) continue;
        if (meshSource(source)) {
            MeshSample m = sampleEmitter(source,p,nextPair(rng));
            if (m.pdf <= 0 || !emitterVisible(p,m)) continue;
            float phase = hgPhase(dot(ray,m.direction),g);
            float weight = continuation ? powerWeight(m.pdf,phase) : 1;
            result += m.light*(weight*phase*pathBeam(p,m.direction,m.reach));
            continue;
        }
        float r = source.intensityRadius.w, d = sqrt(d2);
        float sin2 = min(1.0, r*r / d2);
        float cap = sin2 / (1 + sqrt(1 - sin2));
        l = capDirection(delta / d, cap, nextPair(rng));
        float3 radial = cross(delta, l);
        float reach = max(0, dot(delta, l) - sqrt(max(0, r*r - dot(radial,radial))));
        float visibility = beamVisibility(p,l,reach);
        if (visibility <= 0) continue;
        float fade = 1 - smoothstep(range * 0.8, range, d);
        float gain = 2 * fade * visibility / ((2 - cap) * max(r*r, d2));
        gain *= angularPower(source,l);
        result += source.intensityRadius.rgb * (gain * hgPhase(dot(ray,l), g) * pathBeam(p,l,reach));
    }
    if (nearby.reach > 0)
        result += incidentMesh(p,0,samplePhase(ray,g,nextPair(rng)),nearby);
    return result;
}
