#pragma once
#ifdef COSMIC_VOXEL
#include "Standard/IrradianceVolume.slang"
#endif

float3 volumeLamps(float3 p, float3 direction, float g, uint seed, out float3 moment) {
    moment = 0;
    float3 total = 0;
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
    LampVisibility occlusion = lampVisibility(p,0,grid[0].skyFrame.z > 0);
#endif
#ifdef COSMIC_RAY_QUERY
    float3 toward = 0;
    float3 observer = float3(.2126,.7152,.0722);
    float sum = 0;
    float selectedWeight = 0;
    uint selected = 0;
    NearEmitters nearby = (NearEmitters)0;
#endif
    // Select a source by the intensity at its center. The true shape,
    // direction, phase, visibility and medium transmittance are evaluated
    // at its sampled endpoint and divided by the source probability.
    for (uint i = 0; i < uint(grid[0].skyFrame.z); ++i) {
        PointSource source = grid[0].points[i];
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
        float gain = occlusion.fraction(i);
        if (gain == 0) continue;
        source.intensityRadius.rgb *= gain;
#endif
#ifdef COSMIC_RAY_QUERY
        if (nearEmitter(source,p)) {
            nearby.includeLight(i,source);
            continue;
        }
#endif
        float3 delta = source.positionRange.xyz - p;
        float range = source.positionRange.w;
        float d2 = dot(delta, delta);
        if (d2 >= range*range || d2 < 1e-10) continue;
        float d = sqrt(d2), r = source.intensityRadius.w;
        float3 axis = delta / d;
        float falloff = (1 - smoothstep(range * 0.8, range, d)) / max(r*r, d2);
        float3 value = source.intensityRadius.rgb * (falloff * hgPhase(dot(direction, axis), g));
#ifdef COSMIC_RAY_QUERY
        float weight = dot(value,observer)*spotImportance(source,axis,min(1.0,r/d));
        sum += weight;
        float u = float(hash32(seed + i) >> 8) * (1.0 / 16777216.0);
        if (u * sum < weight) {
            selectedWeight = weight;
            selected = i;
            toward = axis;
            total = value;
        }
#else
        if (meshSource(source)) {
            // Fixed quadrature for the non-temporal fallback.
            float2 offset = frac(float2(0.75487766,0.56984029)*(i+1));
            const uint samples = 4;
            for (uint j = 0; j < samples; ++j) {
                MeshSample m = sampleEmitter(source,p,emitterSequence(j,samples,offset));
                if (m.pdf > 0) total += m.light*(hgPhase(dot(direction,m.direction),g)*
                                                   pathBeam(p,m.direction,m.reach)/samples);
            }
        } else if (spotSource(source)) {
            if (spotImportance(source,axis,min(1.0,r/d)) <= 0) continue;
            const uint samples = 4;
            float2 offset = float2(0,frac(.75487766*(i+1)));
            for (uint j = 0; j < samples; ++j) {
                SpotSample q = sampleSpot(source,delta,d2,emitterSequence(j,samples,offset));
                total += source.intensityRadius.rgb*(q.gain*hgPhase(dot(direction,q.direction),g)*
                                                       pathBeam(p,q.direction,q.reach)/samples);
            }
        } else total += value * pathBeam(p,axis,d);
#endif
    }
#ifdef COSMIC_RAY_QUERY
    float3 close = 0;
    if (nearby.reach > 0) {
        // Phase importance sampling cancels the phase in the integrand.
        float2 uv = float2(uint2(hash32(seed+1583),hash32(seed+2357)) >> 8)/16777216.0;
        float3 wi = samplePhase(direction,g,uv);
        close = incidentMesh(p,0,wi,nearby);
        moment = wi*dot(close,observer);
    }
    if (selectedWeight <= 0) return close;
    PointSource source = grid[0].points[selected];
    float reach = max(0,length(source.positionRange.xyz-p)-source.intensityRadius.w);
    if (meshSource(source)) {
        float2 uv = float2(uint2(hash32(seed+719),hash32(seed+1079)) >> 8)/16777216.0;
        MeshSample m = sampleEmitter(source,p,uv);
        if (m.pdf <= 0 || !emitterVisible(p,m)) return close;
        reach = m.reach;
        toward = m.direction;
        total = m.light*hgPhase(dot(direction,toward),g);
    } else if (spotSource(source)) {
        float2 uv = float2(uint2(hash32(seed+719),hash32(seed+1079)) >> 8)/16777216.0;
        float3 delta = source.positionRange.xyz-p;
        SpotSample q = sampleSpot(source,delta,dot(delta,delta),uv);
        if (q.gain <= 0) return close;
        reach = q.reach;
        toward = q.direction;
        total = source.intensityRadius.rgb*(q.gain*hgPhase(dot(direction,toward),g)*beamVisibility(p,toward,reach));
    } else total *= beamVisibility(p,toward,reach);
    total *= (sum/selectedWeight) * pathBeam(p, toward, reach);
    moment += toward*dot(total,observer);
    total += close;
#endif
    return total;
}

#include "PaneTransport.slang"
#if defined(COSMIC_FOG_CACHE) || defined(COSMIC_CACHE) || defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_CAPTURE_CARDS)
#include "MediumProbes.slang"
#endif

#ifdef COSMIC_RAY_QUERY
float3 sampleVolume(float3 p, float3 direction, inout SampleSequence rng)
#else
float3 sampleVolume(float3 p, float3 direction)
#endif
{
    float g = grid[0].scatter.w;
    float3 sun = solarAxis();
    uint seed = 0;
    float3 value = 0;
#ifdef COSMIC_RAY_QUERY
    seed = hash32(rng.stream ^ rng.index);
    float3 l = capDirection(sun, sourceCap(), nextPair(rng));
    if (grid[0].photometry.x > 0) {
        float tr = beamVisibility(p,l,150)*pathBeam(p,l,150);
        value += solarTint() * weatherTransmission(p) * (grid[0].photometry.x * hgPhase(dot(direction, l), g) * tr * 2 / (2 - sourceCap()));
    }
    // A phase-function sample sees either the dome, an occluder, or the
    // same outgoing surface radiance as a diffuse camera ray.
    float3 wi = samplePhase(direction, g, nextPair(rng));
    RadiancePath path = followPanes(p,wi,rng);
    RayContact hit = path.hit;
    float3 bounced = pathEmission(path);
    if (!hit.valid()) bounced = pathEnvironment(path);
#if defined(COSMIC_FOG_CACHE) || defined(COSMIC_CACHE) || defined(COSMIC_UPDATE_CARDS)
    else {
        uint address = findCard(hit,path.origin+path.direction*hit.t,path.direction);
        // A ray from the medium sees the light reflected at the hit.
        // The bounce history excludes the current direct illumination
        // stored on the receiver, including paired thin-sheet transmission.
        if (address != invalidCard) {
            SurfaceSample receiver = surfaceSamples[address];
            bounced = directLighting(receiver,address) + outgoing[address].rgb +
                      cacheSolarReflection(receiver,path.direction);
        }
    }
#endif
    value += pathResult(path,bounced,rng);
#else
    float tr = pathBeam(p, sun, 150);
    value = solarTint() * weatherTransmission(p) * (grid[0].photometry.x * hgPhase(dot(direction, sun), g) * tr * fallbackShadow(p));
    float3 sky = max(skyCoefficient(0),0)*grid[0].skyColor.rgb*grid[0].photometry.y;
#ifdef COSMIC_VOXEL
    // The first directional moment of Henyey-Greenstein has weight
    // 3g instead of the diffuse cosine kernel's 2.
    IrradianceSample light = probeLighting(p,float3(0));
    float3 axis = direction*(1.5*g);
    value += sky*light.visibility(axis) + light.lamps(axis)/pi + light.bounce(axis)*solarTint() *
             (grid[0].photometry.x*weatherTransmission(p)/pi);
#else
    value += sky;
#endif
#endif
    float3 moment;
    value += volumeLamps(p, direction, g, seed, moment);
    return value * grid[0].scatter.rgb;
}
