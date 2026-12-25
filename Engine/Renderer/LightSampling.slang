#pragma once

// Resample source identities before drawing surface positions. The target
// here is only a positive importance estimate. The exact BRDF, geometry,
// attenuation and visibility are evaluated at the selected source. Dividing
// by the selection probability preserves its contribution in expectation.
struct LightReservoir {
    uint index;
    float weight;
    float total;
};

void addCandidate(inout LightReservoir selected, uint index, float weight, float u) {
    selected.total += weight;
    if (u * selected.total < weight) {
        selected.index = index;
        selected.weight = weight;
    }
}

float risSquare(float value) { return value*value; }

float lampHighlight(float3 v, float3 l, float nv, float nl, float a2, float f0, float cosine) {
    float vh2 = saturate(0.5+0.5*dot(v,l));
    float nh2 = saturate(risSquare(max(0,nv+nl))/max(4*vh2,1e-8));
    float d = a2 / max(risSquare(1+nh2*(a2-1)),1e-9);
    float h = 1-sqrt(vh2);
    float fresnel = lerp(f0,1,h*risSquare(risSquare(h)));
    return d*fresnel * 0.25/max(0.02,nv*cosine+a2);
}

float importance(SurfaceBRDF s, float3 p, float3 face, PointSource light, bool diffuseOnly) {
    float3 delta = toSource(light,p);
    float d2 = dot(delta, delta);
    float r = light.intensityRadius.w;
    if (outsideSource(light,d2) || lacksDirection(light,d2)) return 0;
    if (d2 == 0) return dot(light.intensityRadius.rgb,float3(.2126,.7152,.0722))*distanceWeight(light,0)/(r*r);
    float geometric = dot(face,delta);
    if (!thinSheet(s) && (topCosine(s,delta) < -r || geometric < -r)) return 0;
    float inv = rsqrt(d2);
    float3 l = delta*inv;
    float size = min(1.0,r*inv);
    float cosine = saturate(topCosine(s,l)+size*0.25);
    float3 weights = float3(0.2126,0.7152,0.0722);
    float power = dot(weights,light.intensityRadius.rgb)*spotImportance(light,l,size);
    float falloff = light.directional != 0 ? directionalWeight(light,p) : max(1e-6,distanceWeight(light,d2*inv)) / max(d2,r*r);
    float estimate = cosine;
    if (!diffuseOnly) {
        // Broaden the specular peak by the angular support of the
        // source. No BRDF tables or directional samples inside this loop.
        float3 n = s.wet > 0.5 ? s.coat : s.n;
        float nv = max(0.001,dot(n,s.v));
        float nl = dot(n,l);
        float a2 = (s.wet > 0.5 ? filmAlphaSquared() : s.alphaSquared) + size*size*0.25;
        float f0 = s.wet > 0.5 ? 0.02 : dot(weights,s.f0);
        float spec = lampHighlight(s.v,l,nv,nl,a2,f0,cosine);
        float w = s.wet > 0.5 ? 0 : retroWeight(s);
        [branch] if (w > 0)
            spec = (1-w)*spec + w*lampHighlight(retroView(s).v,l,nv,nl,a2,f0,cosine);
        float base = dot(weights,s.diffuse);
        estimate = cosine*(base+spec);
        if (thinSheet(s)) estimate += backWeight(s)*saturate(-nl+size*0.25)*(base+0.25);
    }
    // A small positive component keeps the proposal supported at
    // terminators, in transmission and on a partially coated substrate.
    return power * falloff * (estimate+0.002);
}

float3 visibleSource(LightReservoir selected, SurfaceBRDF s, float3 p, float3 face, float2 uv, bool diffuseOnly) {
    if (selected.weight <= 0) return 0;
    PointSource light = sourceAt(selected.index);
    bool mesh = meshSource(light);
    float3 l, origin, beam, energy, direction;
    float reach, maximum, gain = 1, disk = 0;
    if (light.directional != 0) {
        l = direction = beam = light.positionRange.xyz;
        if (!sideMatches(s,face,l)) return 0;
        origin = rayStart(p,incidentFace(face,l));
        reach = maximum = light.positionRange.w;
        energy = light.intensityRadius.rgb*directionalWeight(light,p);
    } else if (mesh) {
        MeshSample m = sampleEmitter(light,p,uv);
        if (m.pdf <= 0 || !sideMatches(s,face,m.direction)) return 0;
        l = m.direction;
        reach = m.reach;
        energy = m.light;
        origin = rayStart(p,incidentFace(face,l));
        maximum = emitterSegment(origin,m,beam);
        direction = l;
    } else {
        float3 delta = light.positionRange.xyz-p;
        float d2 = dot(delta,delta);
        float r = light.intensityRadius.w;
        // Integrate the full disk analytically when it lies above both
        // horizons. Visibility and fog still use the sampled segment.
        if (emitterShape(light) == 0 && !spotSource(light) && !thinSheet(s) && dot(face,delta)>r && dot(s.n,delta)>r &&
            (s.wet<=0 || dot(s.coat,delta)>r)) {
            float d = sqrt(d2);
            float sin2 = min(1.0,r*r/d2);
            disk = sin2/(1+sqrt(1-sin2));
            l = delta/d;
            direction = projectedSphere(s.n,l,d,sin2,uv,reach);
            gain = distanceWeight(light,d)/d2;
        } else {
            SphereSample q = sampleSphere(light,delta,d2,uv);
            if (q.gain <= 0 || !sideMatches(s,face,q.direction)) return 0;
            l = direction = q.direction;
            reach = q.reach;
            gain = q.gain;
        }
        origin = rayStart(p,incidentFace(face,direction));
        maximum = sphereSegment(p,origin,direction,reach,beam);
        energy = projectedIntensity(light,direction);
    }

    // Both proposals use the same straight connection and scattering
    // evaluation. Keep the two endpoint offsets out of the solid angle
    // and medium integral for a triangle sampled in world space.
    float3 visibility = castsShadows(light) ?
        shadowResponse(light.shadowFog.rgb,beamColor(origin,beam,maximum)) : float3(1);
    if (!any(visibility > 0)) return 0;
    float3 brdf = diffuseOnly ? s.diffuse*(saturate(dot(s.n,l))/pi) : evaluateDirect(s,l,disk);
    float medium = pathBeam(p,direction,reach);
    return energy * brdf * (gain*visibility*(selected.total/selected.weight)*medium);
}

float3 resampleLights(SurfaceBRDF s, float3 p, float3 face, uint cell, uint count, uint2 pixel, uint sampleIndex, bool split, bool diffuseOnly = false, float mergeBelow = 0) {
    LightReservoir first = (LightReservoir)0;
    LightReservoir second = (LightReservoir)0;
    SampleSequence rng = sequenceAt(pixel, sampleIndex, 44021);
    float2 uv = nextPair(rng);
    NearEmitters nearby = (NearEmitters)0;
    // Each pixel still samples its own point on the light. Stratify
    // just the reservoir decisions across an 8 by 4 camera block.
    uint key = hash32(rng.stream ^ (sampleIndex * 0x9e3779b9u));
    uint rank = 0;
    if (split) {
        uint2 tile = pixel >> uint2(3,2);
        key = hash32(sequenceAt(tile,sampleIndex,89173u).stream ^ (sampleIndex * 0x9e3779b9u));
        rank = ((pixel.x&1u)<<4) | ((pixel.y&1u)<<3) |
               ((pixel.x&2u)<<1) | (pixel.y&2u) | ((pixel.x>>2u)&1u);
    }
    [loop] for (uint word = 0; word < (count+31u)/32u; ++word) {
        uint bits = sourceWord(cell,word,count);
        while (bits != 0) {
            uint index = 32 * word + firstbitlow(bits);
            bits &= bits - 1;
            // Low five bits select an odd multiplier (a permutation
            // modulo 32). Upper bits give an independent uniform shift.
            uint h = hash32(key + index);
            uint perm = (rank * (h | 1u)) & 31u;
            float replace = float((h >> 8) ^ (perm << 19)) * (1.0 / 16777216.0);
            PointSource light = sourceAt(index);
            if (nearEmitter(light,p)) {
                nearby.includeLight(index,light);
                continue;
            }
            float weight = importance(s,p,face,light,diffuseOnly);
            if (split && ((index & 1u) != 0)) addCandidate(second,index,weight,replace);
            else addCandidate(first,index,weight,replace);
        }
    }
    float2 sequence = float2(0.754877666,0.569840291);
    // Both parity reservoirs are marginally proportional to their mass.
    // In weak light select one reservoir by its share of total mass and
    // use the combined normalization for the one remaining connection.
    if (mergeBelow > 0 && split && nearby.reach == 0) {
        float total = first.total + second.total;
        if (total < mergeBelow) {
            if (nextPair(rng).x * total >= first.total) first = second;
            first.total = total;
            split = false;
        }
    }
#ifdef COSMIC_SHORT_GATHER
    // Near emitters need the finite angular integration path. Signal
    // the full integrator before contributing any local radiance.
    if (nearby.reach > 0) return float3(-1);
    float3 result = 0;
#else
    float3 result = gatherNearby(s,p,face,nearby,pixel,sampleIndex,split ? 4u : 2u,diffuseOnly);
#endif
    [loop] for (uint j = 0; j < (split ? 2u : 1u); ++j) {
        LightReservoir selected = j == 0 ? first : second;
        result += visibleSource(selected,s,p,face,frac(uv + selected.index*sequence),diffuseOnly);
    }
    return result;
}

[noinline]
float3 offscreenLights(SurfaceBRDF s, float3 p, float3 face, uint count, inout SampleSequence rng, bool diffuseOnly) {
    if (count == 0) return 0;
    rng.stream += 0x9e3779b9u;
    return resampleLights(s,p,face,0xffffffffu,count,uint2(rng.stream, 1031), rng.index, false, diffuseOnly);
}
