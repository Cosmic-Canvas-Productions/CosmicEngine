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

float importance(SurfaceBRDF s, float3 p, float3 face, PointSource light, bool diffuseOnly) {
    float3 delta = light.positionRange.xyz - p;
    float d2 = dot(delta, delta), range = light.positionRange.w;
    float r = light.intensityRadius.w;
    if (d2 >= range*range || d2 < 1e-10) return 0;
    float geometric = dot(face,delta);
    if (!thinSheet(s) && (topCosine(s,delta) < -r || geometric < -r)) return 0;
    float inv = rsqrt(d2);
    float3 l = delta*inv;
    float size = min(1.0,r*inv);
    float cosine = saturate(topCosine(s,l)+size*0.25);
    float3 weights = float3(0.2126,0.7152,0.0722);
    float power = dot(weights,light.intensityRadius.rgb)*spotImportance(light,l,size);
    float falloff = max(1e-6,1-smoothstep(0.8*range,range,d2*inv)) / max(d2,r*r);
    float estimate = cosine;
    if (!diffuseOnly) {
        // Broaden the specular peak by the angular support of the
        // source. No BRDF tables or directional samples inside this loop.
        float3 n = s.wet > 0.5 ? s.coat : s.n;
        float nv = max(0.001,dot(n,s.v));
        float nl = dot(n,l);
        float vh2 = saturate(0.5+0.5*dot(s.v,l));
        float nh2 = saturate(risSquare(max(0,nv+nl))/max(4*vh2,1e-8));
        float a2 = (s.wet > 0.5 ? filmAlphaSquared() : s.alphaSquared) + size*size*0.25;
        float d = a2 / max(risSquare(1+nh2*(a2-1)),1e-9);
        float f0 = s.wet > 0.5 ? 0.02 : dot(weights,s.f0);
        float h = 1-sqrt(vh2);
        float fresnel = lerp(f0,1,h*risSquare(risSquare(h)));
        float base = dot(weights,s.diffuse);
        float spec = d*fresnel * 0.25/max(0.02,nv*cosine+a2);
        estimate = cosine*(base+spec);
        if (thinSheet(s)) estimate += s.weave.y*saturate(-nl+size*0.25)*(base+0.25);
    }
    // A small positive component keeps the proposal supported at
    // terminators, in transmission and on a partially coated substrate.
    return power * falloff * (estimate+0.002);
}

float3 visibleSource(LightReservoir selected, SurfaceBRDF s, float3 p, float3 face, float2 uv, bool diffuseOnly) {
    if (selected.weight <= 0) return 0;
    PointSource light = grid[0].points[selected.index];
    bool mesh = meshSource(light);
    float3 l, origin, beam, energy;
    float reach, maximum, gain = 1, disk = 0;
    if (mesh) {
        MeshSample m = sampleEmitter(light,p,uv);
        if (m.pdf <= 0 || !sideMatches(s,face,m.direction)) return 0;
        l = m.direction;
        reach = m.reach;
        energy = m.light;
        origin = rayStart(p,incidentFace(face,l));
        maximum = emitterSegment(origin,m,beam);
    } else {
        float3 delta = light.positionRange.xyz-p;
        float d2 = dot(delta,delta), range = light.positionRange.w;
        float r = light.intensityRadius.w, distance = sqrt(d2);
        float sin2 = min(1.0,r*r/d2);
        float cap = sin2/(1+sqrt(1-sin2));
        l = capDirection(delta/distance,cap,uv);
        if (!sideMatches(s,face,l)) return 0;
        float h = cap*uv.x;
        reach = distance*(1-h)-sqrt(max(0,r*r-d2*h*(2-h)));
        origin = rayStart(p,incidentFace(face,l));
        beam = l;
        maximum = reach;
        float fade = 1-smoothstep(0.8*range,range,distance);
        gain = 2*fade/((2-cap)*max(d2,r*r))*angularPower(light,l);
        // Keep visibility on the sampled segment. For a sphere fully
        // above the horizon, integrate the glossy lobe over its disk
        // instead of hoping a single direction lands on a glint.
        if (!diffuseOnly && !spotSource(light) && !thinSheet(s) &&
            dot(face,delta)>r && dot(s.n,delta)>r && (s.wet<=0 || dot(s.coat,delta)>r)) {
            disk = cap;
            l = delta/distance;
            gain = fade/max(d2,r*r);
        }
        energy = light.intensityRadius.rgb;
    }

    // Both proposals use the same straight connection and scattering
    // evaluation. Keep the two endpoint offsets out of the solid angle
    // and medium integral for a triangle sampled in world space.
    float visibility = beamVisibility(origin,beam,maximum);
    if (visibility <= 0) return 0;
    float3 brdf = diffuseOnly ? s.diffuse*(saturate(dot(s.n,l))/pi) : evaluateDirect(s,l,disk);
    float medium = pathBeam(mesh ? p : origin,mesh ? l : beam,max(0,reach));
    return energy * brdf * (gain*visibility*(selected.total/selected.weight)*medium);
}

float3 resampleLights(SurfaceBRDF s, float3 p, float3 face, uint2 mask, uint2 pixel, uint sampleIndex, bool split, bool diffuseOnly = false, float mergeBelow = 0) {
    LightReservoir first = (LightReservoir)0;
    LightReservoir second = (LightReservoir)0;
    SampleSequence rng = sequenceAt(pixel, sampleIndex, 44021);
    float2 uv = nextPair(rng);
    NearEmitters nearby = (NearEmitters)0;
    uint key = hash32(rng.stream ^ (sampleIndex * 0x9e3779b9u));
    [unroll] for (uint word = 0; word < 2; ++word) {
        uint bits = mask[word];
        while (bits != 0) {
            uint index = 32 * word + firstbitlow(bits);
            bits &= bits - 1;
            float replace = float(hash32(key + index) >> 8) * (1.0 / 16777216.0);
            PointSource light = grid[0].points[index];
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

float3 offscreenLights(SurfaceBRDF s, float3 p, float3 face, uint count, inout SampleSequence rng, bool diffuseOnly) {
    if (count == 0) return 0;
    uint2 mask = uint2(count >= 32 ? 0xffffffffu : (1u << count) - 1u,
                       count <= 32 ? 0u : (0xffffffffu >> (64u - count)));
    rng.stream += 0x9e3779b9u;
    return resampleLights(s, p, face, mask, uint2(rng.stream, 1031), rng.index, false, diffuseOnly);
}
