#pragma once
#ifdef COSMIC_VOXEL
#include "Standard/IrradianceVolume.slang"
#endif

// The same world sample sees the previous eye along a different axis.
// Reuse each light and its visibility, changing just the phase response.
struct PhaseShift {
    float3 previous;
    float g;
    // 1 - HG(previous)/HG(current). The normalization cancels.
    float delta(float3 direction, float3 toward) {
        float3 pole = (2*g)*toward;
        float k = 1+g*g;
        float ratio = (k-dot(direction,pole))/(k-dot(previous,pole));
        return 1-ratio*sqrt(ratio);
    }
};

float3 volumeLamps(float3 p, float3 direction, float g, uint seed, out float3 moment,
                   PhaseShift phaseShift, inout float3 correction) {
    moment = 0;
    float3 total = 0;
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
    LampVisibility occlusion = (LampVisibility)0;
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
        PointSource source = sourceAt(i);
        source.intensityRadius.rgb*=fogGain(source,direction);
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
        if ((i&63u) == 0) occlusion = lampVisibility(p,0,true,i>>6);
        float gain = castsShadows(source) ? occlusion.fraction(i&63u) : 1;
        source.intensityRadius.rgb *= shadowResponse(source.shadowFog.rgb,gain);
        if (!any(source.intensityRadius.rgb>0)) continue;
#endif
#ifdef COSMIC_RAY_QUERY
        if (nearEmitter(source,p)) {
            nearby.includeLight(i,source);
            continue;
        }
#endif
        float3 delta = toSource(source,p);
        float range = source.positionRange.w;
        float d2 = dot(delta, delta);
        if (outsideSource(source,d2) || lacksDirection(source,d2)) continue;
        float d = sqrt(d2), r = source.intensityRadius.w;
        float3 axis = d>0 ? delta/d : direction;
        float falloff = source.directional != 0 ? directionalWeight(source,p) : distanceWeight(source,d) / max(r*r, d2);
        float3 value = source.intensityRadius.rgb * (falloff * hgPhase(dot(direction, axis), g));
#ifdef COSMIC_RAY_QUERY
        float weight = dot(value,observer)*spotImportance(source,axis,min(1.0,r/d));
        sum += weight;
        float u = float(hash32(seed + i) >> 8) * (1.0 / 16777216.0);
        if (u * sum < weight) {
            selectedWeight = weight;
            selected = i;
        }
#else
        if (meshSource(source)) {
            // Fixed quadrature for the non-temporal fallback.
            float2 offset = frac(float2(0.75487766,0.56984029)*(i+1));
            const uint samples = 4;
            for (uint j = 0; j < samples; ++j) {
                MeshSample m = sampleEmitter(source,p,emitterSequence(j,samples,offset));
                if (m.pdf > 0) {
                    float3 incident = m.light*(hgPhase(dot(direction,m.direction),g)*
                                               pathBeam(p,m.direction,m.reach)/samples);
                    total += incident;
                    correction += incident * phaseShift.delta(direction,m.direction);
                }
            }
        } else if (spotSource(source) || emitterShape(source)!=0) {
            if (spotImportance(source,axis,min(1.0,r/d)) <= 0) continue;
            const uint samples = 4;
            float2 offset = float2(0,frac(.75487766*(i+1)));
            for (uint j = 0; j < samples; ++j) {
                SphereSample q = sampleSphere(source,delta,d2,emitterSequence(j,samples,offset));
                float3 incident = projectedIntensity(source,q.direction,true)*(q.gain*hgPhase(dot(direction,q.direction),g)*
                                                             pathBeam(p,q.direction,q.reach)/samples);
                total += incident;
                correction += incident * phaseShift.delta(direction,q.direction);
            }
        } else {
            float3 incident = value * pathBeam(p,axis,source.directional != 0 ? range : d);
            total += incident;
            correction += incident * phaseShift.delta(direction,axis);
        }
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
        correction += close * phaseShift.delta(direction,wi);
    }
    if (selectedWeight <= 0) return close;
    PointSource source = sourceAt(selected);
    source.intensityRadius.rgb*=fogGain(source,direction);
    float reach;
    float2 uv = float2(uint2(hash32(seed+719),hash32(seed+1079)) >> 8)/16777216.0;
    if (source.directional != 0) {
        reach = source.positionRange.w;
        toward = source.positionRange.xyz;
        total = source.intensityRadius.rgb*directionalWeight(source,p)*hgPhase(dot(direction,toward),g);
    } else if (meshSource(source)) {
        MeshSample m = sampleEmitter(source,p,uv);
        if (m.pdf <= 0 || !emitterVisible(p,m)) return close;
        reach = m.reach;
        toward = m.direction;
        total = m.light*hgPhase(dot(direction,toward),g);
    } else {
        float3 delta = source.positionRange.xyz-p;
        SphereSample q = sampleSphere(source,delta,dot(delta,delta),uv);
        if (q.gain <= 0) return close;
        reach = q.reach;
        toward = q.direction;
        total = projectedIntensity(source,toward,true)*(q.gain*hgPhase(dot(direction,toward),g));
    }
    if (!meshSource(source) && castsShadows(source))
        total*=shadowResponse(source.shadowFog.rgb,beamVisibility(p,toward,reach));
    total *= (sum/selectedWeight) * pathBeam(p, toward, reach);
    moment += toward*dot(total,observer);
    correction += total * phaseShift.delta(direction,toward);
    total += close;
#endif
    return total;
}

// Medium probes integrate isotropic illumination without camera history.
float3 volumeLamps(float3 p, float3 direction, float g, uint seed, out float3 moment) {
    PhaseShift phaseShift = {direction, g};
    float3 unused = 0;
    return volumeLamps(p, direction, g, seed, moment, phaseShift, unused);
}

#include "PaneTransport.slang"
#if defined(COSMIC_FOG_CACHE) || defined(COSMIC_CACHE) || defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_CAPTURE_CARDS)
#include "MediumProbes.slang"
#endif

#ifdef COSMIC_RAY_QUERY
float3 sampleVolume(float3 p, float3 direction, inout SampleSequence rng, PhaseShift phaseShift, out float3 correction)
#else
float3 sampleVolume(float3 p, float3 direction, PhaseShift phaseShift, out float3 correction)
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
        float tr = beamVisibility(p,l,rayReach())*pathBeam(p,l,rayReach());
        value += solarTint() * weatherTransmission(p) * (grid[0].photometry.x * hgPhase(dot(direction, l), g) * tr * 2 / (2 - sourceCap()));
    }
    correction = value * phaseShift.delta(direction,l);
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
    // The sample already contains the current phase divided by its
    // sampling density. Weight it by the same ratio as explicit lights.
    float3 environment = pathResult(path,bounced,rng);
    correction += environment * phaseShift.delta(direction,wi);
    value += environment;
#else
    float tr = pathBeam(p, sun, rayReach());
    value = solarTint() * weatherTransmission(p) * (grid[0].photometry.x * hgPhase(dot(direction, sun), g) * tr * fallbackShadow(p));
    correction = value * phaseShift.delta(direction,sun);
    float3 sky = max(skyCoefficient(0),0)*grid[0].skyColor.rgb*grid[0].photometry.y;
#ifdef COSMIC_VOXEL
    // The first directional moment of Henyey-Greenstein has weight
    // 3g instead of the diffuse cosine kernel's 2.
    IrradianceSample light = probeLighting(p,float3(0));
    float3 axis = direction*(1.5*g);
    float3 previous = phaseShift.previous*(1.5*g);
    float3 scale = solarTint() * (grid[0].photometry.x*weatherTransmission(p)/pi);
    float3 indirect = sky*light.visibility(axis) + light.lamps(axis)/pi + light.bounce(axis)*scale;
    // The same voxel coefficients evaluate both directions.
    correction += indirect - (sky*light.visibility(previous) + light.lamps(previous)/pi + light.bounce(previous)*scale);
    value += indirect;
#else
    value += sky;
#endif
#endif
    float3 moment;
    value += volumeLamps(p, direction, g, seed, moment, phaseShift, correction);
    correction *= grid[0].scatter.rgb;
    return value * grid[0].scatter.rgb;
}
