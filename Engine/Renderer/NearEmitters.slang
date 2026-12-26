#pragma once

// Area samples can be arbitrarily close to a receiving surface. Within
// 1.25 source radii integrate over incident directions instead. The
// enclosing spheres give a finite ray length by the triangle inequality.
// Only bound mesh lights have a corresponding surface in the ray scene.
bool nearEmitter(PointSource source, float3 p) {
    // The projected panel shortcut assumes constant radiance. Textured
    // sources keep sampling the original triangle UVs at every distance.
    if (grid[0].moving.z == 0 || !meshSource(source) || source.textureScale>0) return false;
    float3 delta = source.positionRange.xyz-p;
    float r = source.intensityRadius.w;
    return dot(delta,delta) < 1.5625*r*r && any(source.intensityRadius.rgb > 0);
}

// Queries only need to test the first visible hit. Recheck that
// source against the receiver instead of limiting the set to one mask.
struct NearEmitters {
    uint first, last, count;
    float reach;

    [mutating]
    void includeLight(uint i, PointSource source) {
        first = count==0 ? i : min(first,i);
        last = max(last,i);
        ++count;
        reach = max(reach,2.25*source.intensityRadius.w);
    }
    bool inRange(uint i) { return count!=0 && i>=first && i<=last; }
    bool contains(uint i,float3 p) {
        if (!inRange(i)) return false;
        return nearEmitter(sourceAt(i),p);
    }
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
        if (!lights.inRange(code-1)) return 0;
        PointSource source = sourceAt(code-1);
        if (!nearEmitter(source,p)) return 0;
        // nearEmitter excludes textured sources. They keep their
        // original triangle and UV sampling in the regular reservoir.
        return emittedRadiance(source)*(through*rangeFade(source,p)*pathBeam(p,l,hit.t));
    }
    return 0;
#else
    // Unoccluded reference for the lamps inspection view. Retain the
    // fixture's winding and self-occlusion, ignoring intervening scenery.
    float3 value = 0;
    [loop] for (uint i=lights.first;lights.count!=0 && i<=lights.last;++i) {
        PointSource source=sourceAt(i);
        if (!nearEmitter(source,p)) continue;
        float reach=panelIntersection(source,projectionAt(i),origin,l);
        if (reach>0) value+=emittedRadiance(source)*(rangeFade(source,p)*pathBeam(p,l,reach));
    }
    return value;
#endif
}

#if defined(COSMIC_RAY_QUERY) && !defined(COSMIC_REFERENCE)
#include "AngularEmitter.slang"
#endif

// The scattering proposal covers every nearby fixture. For one compact
// mesh use its exact angular density instead, retaining a fraction of
// scattering samples for polished surfaces and clear coats.
float3 gatherNearby(SurfaceBRDF s, float3 p, float3 face, NearEmitters lights,
                    uint2 pixel, uint sampleIndex, uint samples, bool diffuseOnly) {
    if (lights.reach == 0) return 0;
    SampleSequence rng = sequenceAt(pixel,sampleIndex,92717u);
    float2 offset = nextPair(rng);
    float roll = nextPair(rng).x;
    float2 chance = diffuseOnly ? float2(0) : scatterChances(s);
    float3 result = 0;
    uint scatter = samples;
    float angularMass = 0;
#if defined(COSMIC_RAY_QUERY) && !defined(COSMIC_REFERENCE)
    if (samples > 1 && lights.count == 1) {
        uint index = lights.first;
        PointSource source = sourceAt(index);
        AngularEmitter panel = (AngularEmitter)0;
        panel.prepare(source,p);
        if (panel.omega > 0) {
            scatter = !diffuseOnly && (s.wet > 0 || s.alphaSquared < .04) ? samples/2 : 0;
            uint paths = samples-scatter;
            angularMass = float(paths)/panel.omega;
            float3 emission = emittedRadiance(source)*rangeFade(source,p);
            [loop] for (uint j = 0; j < paths; ++j) {
                MeshSample point = panel.samplePoint(p,emitterSequence(j,paths,offset));
                float3 d = point.direction;
                if (point.pdf <= 0 || !sideMatches(s,face,d)) continue;
                // Trace to this particular patch. If projected triangles
                // overlap, a nearer one must occlude the selected sample.
                point.light = emission;
                if (!emitterVisible(rayStart(p,incidentFace(face,d)),point)) continue;
                float3 response = diffuseOnly ? s.diffuse*(saturate(dot(s.n,d))/pi) : evaluateDirect(s,d);
                float pdf = angularMass;
                if (scatter > 0) pdf += float(scatter)*scatterDensity(s,d,chance);
                result += point.light*response*(pathBeam(p,d,point.reach)/pdf);
            }
            offset = nextPair(rng);
        }
    }
#endif
    [loop] for (uint j = 0; j < scatter; ++j) {
        float2 uv = emitterSequence(j,scatter,offset);
        float3 l, weight;
        float3 side = face;
        if (diffuseOnly) {
            l = cosineDirection(s.n,uv);
            if (dot(l,face) <= 0) continue;
            weight = s.diffuse/float(scatter);
        } else {
            float spread;
            float choice = frac(roll+j*0.61803398875);
            if (!sampleScatter(s,face,chance,choice,uv,l,side,spread)) continue;
            float pdf = scatterDensity(s,l,chance);
            if (pdf <= 0) continue;
            weight = evaluateDirect(s,l)/(float(scatter)*pdf+angularMass);
        }
        result += weight*incidentMesh(p,side,l,lights);
    }
    return result;
}
