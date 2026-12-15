#pragma once

// Area samples can be arbitrarily close to a receiving surface. Within
// 1.25 source radii integrate over incident directions instead. The
// enclosing spheres give a finite ray length by the triangle inequality.
// Only bound mesh lights have a corresponding surface in the ray scene.
bool nearEmitter(PointSource source, float3 p) {
    if (grid[0].moving.z == 0 || !meshSource(source)) return false;
    float3 delta = source.positionRange.xyz-p;
    float r = source.intensityRadius.w;
    return dot(delta,delta) < 1.5625*r*r && any(source.intensityRadius.rgb > 0);
}

struct NearEmitters {
    uint2 mask;
    float reach;

    [mutating]
    void includeLight(uint i, PointSource source) {
        mask[i>>5] |= 1u << (i&31u);
        reach = max(reach,2.25*source.intensityRadius.w);
    }
    bool contains(uint i) { return (mask[i>>5] & (1u << (i&31u))) != 0; }
};

// Trace a straight connection. The first opaque hit must be a selected
// emitter, seen from its front. Transmit through glass just as in a
// shadow query. Volumetric receivers pass a zero face for no offset.
float3 incidentMesh(float3 p, float3 face, float3 l, NearEmitters lights) {
    float3 origin = rayStart(p,face);
#ifdef COSMIC_RAY_QUERY
    float reach = lights.reach+length(origin-p)+0.0001;
    float minimum = 0.0001, through = 1;
    [loop] for (uint j = 0; j < maxPaneEvents; ++j) {
        RayContact hit = traceSurface(origin,l,minimum,reach,transportMask);
        if (!hit.valid()) return 0;
        if (hit.pane) {
            float3 side;
            through *= hitPane(hit,l,side).y;
            minimum = hit.t+0.0001;
            if (minimum >= reach || through <= 0) return 0;
            continue;
        }
        uint code = frontEmitter(hit,l);
        if (code == 0) return 0;
        if (!lights.contains(code-1)) return 0;
        PointSource source = grid[0].points[code-1];
        return emittedRadiance(source)*(through*rangeFade(source,p)*pathBeam(p,l,hit.t));
    }
    return 0;
#else
    // Unoccluded reference for the lamps inspection view. Retain the
    // fixture's winding and self-occlusion, ignoring intervening scenery.
    float3 value = 0;
    [unroll] for (uint word = 0; word < 2; ++word) {
        uint bits = lights.mask[word];
        [loop] while (bits != 0) {
            uint index = firstbitlow(bits) + 32*word;
            bits &= bits-1;
            PointSource source = grid[0].points[index];
            float reach = panelIntersection(source,grid[0].projections[index],origin,l);
            if (reach > 0) value += emittedRadiance(source)*(rangeFade(source,p)*pathBeam(p,l,reach));
        }
    }
    return value;
#endif
}

// A single mixture proposal covers every nearby fixture. The probability
// of selecting a light and the area Jacobian both disappear from its weight.
float3 gatherNearby(SurfaceBRDF s, float3 p, float3 face, NearEmitters lights,
                    uint2 pixel, uint sampleIndex, uint samples, bool diffuseOnly) {
    if (lights.reach == 0) return 0;
    SampleSequence rng = sequenceAt(pixel,sampleIndex,92717u);
    float2 offset = nextPair(rng);
    float roll = nextPair(rng).x;
    float2 chance = diffuseOnly ? float2(0) : scatterChances(s);
    float3 result = 0;
    [loop] for (uint j = 0; j < samples; ++j) {
        float2 uv = emitterSequence(j,samples,offset);
        float3 l, weight;
        float3 side = face;
        if (diffuseOnly) {
            l = cosineDirection(s.n,uv);
            if (dot(l,face) <= 0) continue;
            weight = s.diffuse;
        } else {
            float spread;
            float choice = frac(roll+j*0.61803398875);
            if (!sampleScatter(s,face,chance,choice,uv,l,side,spread)) continue;
            float pdf = scatterDensity(s,l,chance);
            if (pdf <= 0) continue;
            weight = evaluateDirect(s,l)/pdf;
        }
        result += weight*incidentMesh(p,side,l,lights);
    }
    return result/float(samples);
}
