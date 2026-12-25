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

// A connection originating inside a material needs the same sequence of
// exit faces as the continuation ray. Starting an ordinary shadow ray at
// that point would cull its first exit or treat it as an entry.
[noinline]
float3 mediumConnection(float3 p,float3 direction,float reach,RayVolumes media,
                        bool shadows=true,float3 shadowColor=float3(0)) {
    if (media.depth==0)
        return pathBeam(p,direction,reach)*
            (shadows ? shadowResponse(shadowColor,beamVisibility(p,direction,reach)) : float3(1));
    float3 weight=1;
    float previous=0;
    [loop] for (uint j=0;j<maxPaneEvents;++j) {
        float minimum=previous==0 ? .0001 : asfloat(asuint(previous)+1u);
        if (minimum>=reach) return weight;
        RayContact hit=traceSurface(p,direction,minimum,reach,transportMask,interiorSlot(media));
        weight*=segmentColor(media,hit.t-previous);
        if (!hit.valid() || !any(weight>0)) return weight;
        previous=hit.t;
        if (transmissionPacket(hit.packet)) {
            weight*=transmittedBeam(hit,direction,true);
            if (closedVolume(volumeData(hit.packet))) crossBoundary(media,hit.packet);
            if (media.depth==0) {
                float3 start=p+previous*direction;
                float distance=max(0,reach-previous);
                return weight*pathBeam(start,direction,distance)*
                       (shadows ? shadowResponse(shadowColor,beamColor(start,direction,distance)) : float3(1));
            }
        } else if (shadows) {
            if (!hit.pane) return weight*shadowColor;
            float3 face;
            weight*=hitPane(hit,direction,face).y;
        }
    }
    return 0;
}

float3 directMedium(float3 p,float3 ray,float g,RayVolumes media,bool continuation,inout SampleSequence rng) {
    float3 result = 0;
    float3 l = capDirection(solarAxis(), sourceCap(), nextPair(rng));
    if (grid[0].photometry.x > 0) {
        float phase = hgPhase(dot(ray,l), g);
        float mis = continuation ? powerWeight(solarDensity(), phase) : 1;
        float lux = grid[0].photometry.x * weatherTransmission(p) * (2 * sourceCap() / (sourceSine() * sourceSine()));
        result += solarTint() * (phase * lux * mis * mediumConnection(p,l,rayReach(),media));
    }
    float pdf;
    float2 choice = nextPair(rng);
    l = sampleSky(choice, nextPair(rng), pdf);
    if (grid[0].photometry.y > 0) {
        float phase = hgPhase(dot(ray,l), g);
        float mis = continuation ? powerWeight(pdf, phase) : 1;
        result += skyValue(l) * (phase * mis * mediumConnection(p,l,rayReach(),media) / pdf);
    }
    NearEmitters nearby = (NearEmitters)0;
    for (uint i = 0; i < camera.pointCount; ++i) {
        PointSource source = sourceAt(i);
        // FBX fog changes atmospheric scattering only. Interior volume
        // lighting and ordinary surfaces still see the full source.
        if (media.depth==0) source.intensityRadius.rgb*=fogGain(source,ray);
        if (!continuation && media.depth==0 && nearEmitter(source,p)) {
            nearby.includeLight(i,source);
            continue;
        }
        if (source.directional != 0) {
            l = source.positionRange.xyz;
            float limit = source.positionRange.w;
            result += source.intensityRadius.rgb * directionalWeight(source,p) * (hgPhase(dot(ray,l),g) *
                                                    mediumConnection(p,l,limit,media,castsShadows(source),source.shadowFog.rgb));
            continue;
        }
        float3 delta = source.positionRange.xyz - p;
        float d2 = dot(delta,delta);
        if (outsideSource(source,d2) || lacksDirection(source,d2) || !any(source.intensityRadius.rgb > 0)) continue;
        if (meshSource(source)) {
            MeshSample m = sampleEmitter(source,p,nextPair(rng));
            if (m.pdf <= 0) continue;
            float3 link;
            float reach=emitterSegment(p,m,link);
            m.light*=mediumConnection(p,link,reach,media);
            float phase = hgPhase(dot(ray,m.direction),g);
            float weight = continuation ? powerWeight(m.pdf,phase) : 1;
            result += m.light*(weight*phase);
            continue;
        }
        SphereSample s = sampleSphere(source,delta,d2,nextPair(rng));
        if (s.gain <= 0) continue;
        float3 visibility=mediumConnection(p,s.direction,s.reach,media,castsShadows(source),source.shadowFog.rgb);
        result += projectedIntensity(source,s.direction,true) *
            (s.gain*visibility*hgPhase(dot(ray,s.direction),g));
    }
    if (nearby.reach > 0)
        result += incidentMesh(p,0,samplePhase(ray,g,nextPair(rng)),nearby);
    return result;
}
