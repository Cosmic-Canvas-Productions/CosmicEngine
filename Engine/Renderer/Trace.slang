#pragma once
#include "RayDomain.slang"

// Keep shadow rays independent of camera culling. Opaque transport excludes
// non-casters such as glass and the emitting shells enclosing point sources.
static const uint shadowMask = 1u;
static const uint surfaceMask = 2u;
static const uint paneMask = 8u;
static const uint decalMask = 16u;
// RayScene marks deforming shadow casters and panes with an additional
// bit so fixed, previously clear segments need test only the new pose.
static const uint deformingMask = 32u;
static const uint transportMask = shadowMask | paneMask;
static const uint maxPaneEvents = 16;
#include "Pane.slang"

struct RayContact {
    float t;
    uint packet;
    uint triangle;
    float2 barycentric;
    bool pane;
    bool valid() { return packet != 0xffffffffu; }
};

#include "Coverage.slang"
#ifdef COSMIC_RESIDENT_MATERIALS
static const uint transmissiveMaterials = 0;
#else
[vk::constant_id(2710)]
const uint transmissiveMaterials = 0;
#endif

bool transmissionPacket(uint packet) {
    if (transmissiveMaterials==0 || packet==0xffffffffu) return false;
    return materials[drawPackets[packet].z].y==8;
}

// A ray carries the ordered volume boundaries it has entered. Addresses
// refer to draws, so nested instances can share one material and different
// material slots on a single volume can meet at a seam. The ordinary pane
// event budget also bounds the maximum number of outstanding entries.
struct RayVolumes {
    uint depth;
    uint band; // zero is RGB, otherwise one-based after spectral sampling
    uint entries[maxPaneEvents];
#ifdef COSMIC_STANDARD_LAYERS
    // Entry UVs define each nested medium until its matching exit.
    // The RGB lanes are single-event scattering albedos. W is g.
    float4 mediumScatter[maxPaneEvents];
#endif
    float indices[maxPaneEvents]; // sampled on entry, including under nested media
};
bool volumeTransport() { return (materialLayoutFeatures&(2u<<23))!=0; }
uint interiorSlot(RayVolumes media) {
    if (!volumeTransport() || media.depth==0) return 0xffffffffu;
    return drawPackets[media.entries[media.depth-1]].y;
}
MaterialExtras volumeData(uint packet) {
    return materialExtras(drawPackets[packet].z);
}
bool closedVolume(MaterialExtras extra) {
    return volumeTransport() && (opticalMask(extra)&2u)!=0 && opticalFactor(extra,5).z>0;
}
float3 segmentColor(RayVolumes media,float distance) {
    if (!volumeTransport() || media.depth==0) return 1;
    MaterialExtras extra=volumeData(media.entries[media.depth-1]);
    return volumeTransmittance(opticalFactor(extra,1),distance);
}
void crossBoundary(inout RayVolumes media,uint packet,float ior=1,float4 scatter=0) {
    if (interiorSlot(media)==drawPackets[packet].y) --media.depth;
    else if (media.depth<maxPaneEvents) {
        media.entries[media.depth]=packet;
        media.indices[media.depth]=ior;
#ifdef COSMIC_STANDARD_LAYERS
        media.mediumScatter[media.depth]=scatter;
#endif
        ++media.depth;
    }
}

// A narrow connection has no ray-cone footprint. Use camera sampling at
// the base level, including independent opacity and specular maps.
[noinline]
float3 transmittedBeam(RayContact hit,float3 direction,bool measured=false) {
    uint4 packet=drawPackets[hit.packet];
    MaterialExtras extra=materialExtras(packet.z);
    if (extra.flags==0) return 0;
    uint first=packet.x+hit.triangle*3;
    uint a=indexStream[first], b=indexStream[first+1], c=indexStream[first+2];
    float3 bary=float3(1-hit.barycentric.x-hit.barycentric.y,hit.barycentric);
    extra.inputs=triangleInputs(uint3(a,b,c),bary,0,0,packet.z);
    float4 uv=asfloat(vertexStream.Load4(40*a+24))*bary.x+asfloat(vertexStream.Load4(40*b+24))*bary.y+
              asfloat(vertexStream.Load4(40*c+24))*bary.z;
    // Only the terms attenuating this straight segment are needed.
    // Share one mip-zero lookup site across maps. This loop occurs
    // inside every direct-light visibility query, including secondary hits.
    float4 base=materialFactors(extra,0);
    float4 surface=materialFactors(extra,1);
    float coat=materialFactors(extra,2).z;
    float transmission=materialFactors(extra,3).y;
    float ior=sampledIndex(extra,uv,0,0,true);
    float4 throughTint=transmissionFilter(extra,uv,0,0,true);
    uint4 film=nativeDirectory[extra.first+8];
    bool specular=(extra.flags&4u)!=0;
    bool alpha=(extra.flags&2u)!=0;
    if (!alpha) base.a=1;
    base*=vertexTint(a,b,c,bary);
    uint4 metallic=nativeDirectory[extra.first+10];
    uint4 opacity=nativeDirectory[extra.first+11];
    float metal=specular ? 0 : surface.y;
    uint mask=opticalMask(extra);
    float4 dielectric=1;
    float thickness=0;
    float4 sheen=0,interference=0;
    float filmDepth=1;
    if ((mask&1u)!=0) dielectric=opticalFactor(extra,0);
    if ((mask&2u)!=0) thickness=opticalFactor(extra,5).z;
    if ((mask&4u)!=0) sheen=opticalFactor(extra,2);
    if ((mask&16u)!=0) interference=opticalFactor(extra,3);
    // Only the unscattered portion of thin-wall transmission travels
    // on a straight shadow segment. In a volume the Beer term already
    // accounts for all extinction, including scattering.
    bool sheetScatter=(mask&256u)!=0 && thickness<=0;
    float strength=sheetScatter ? opticalFactor(extra,4).a : 0;
    uint count=sheetScatter ? 15u : (mask&16u)!=0 ? 14u : (mask&4u)!=0 ? 11u : (mask&3u)!=0 ? 9u : 6u;
    // A straight dielectric connection ignores roughness and normal maps.
    // The packed surface contributes only blue times the current metallic
    // factor. Require exact +0 and unadjusted UNORM data, so a float sample
    // or expression cannot conceal a nonfinite product. Keep all independent
    // scalar overrides and raw replacements below, including animated draws.
    if (count==6 && !specular && asuint(metal)==0u && (extra.flags&64u)==0 &&
        (additionalMaterialFeatures&((1u<<16)|(1u<<20)))==0 &&
        nativeMap(extra,0)==0 && nativeMap(extra,5)==0 && nativeMap(extra,8)==0 &&
        nativeMap(extra,10)==0 && nativeMap(extra,11)==0) count=0;
    [loop] for (uint k=0;k<count;++k) {
        uint map=k<2 ? k : k==2 ? 5u : k==3 ? 8u : k==4 ? 10u : 11u;
        uint bits=k==0 ? extra.sampling.x : k==1 ? extra.sampling.y&4095u : k==2 ? film.x :
                  k==3 ? film.w : k==4 ? metallic.x : opacity.x;
        if (k>=6) {
            map=14+k-6;
            if (k==11 || opticalAddress(extra,k-6)==0) continue; // no anisotropic lobe on a straight segment
            bits=opticalSampler(extra,k-6);
        } else if (nativeMap(extra,map)==0) continue;
        bool sheenMask=k==9 && layerChannel(bits)!=0;
        bool color=k==0 || (k==1 && specular) || k==7 || (k==9 && !sheenMask);
        float4 texel=nativeAtBase(extra,map,uv,bits,color,k==0 && alpha);
        if (k==0) base*=float4(texel.rgb,alpha ? texel.a : 1);
        else if (k==1) {
            surface*=texel;
            if (!specular) metal*=texel.b;
        } else if (k==2) coat*=layerValue(texel,bits,texel.r);
        else if (k==3) transmission*=layerValue(texel,bits,texel.r);
        else if (k==4) metal=saturate(scalarValue(texel,metallic));
        else if (k==5 && alpha) base.a*=saturate(scalarValue(texel,opacity));
        else if (k==6) dielectric.a*=layerValue(texel,bits,texel.a);
        else if (k==7) dielectric.rgb*=texel.rgb;
        else if (k==8) thickness*=layerValue(texel,bits,texel.g);
        else if (k==9) sheen.rgb*=sheenMask ? float3(layerValue(texel,bits,texel.r)) : texel.rgb;
        else if (k==10) sheen.a*=layerValue(texel,bits,texel.a);
        else if (k==12) interference.a*=layerValue(texel,bits,texel.r);
        else if (k==13) filmDepth=layerValue(texel,bits,texel.g);
        else if (k==14) strength*=layerValue(texel,bits,texel.a);
    }
    if ((nativeDirectory[extra.first+3].w&2u)!=0) metal=asfloat(metallic.w);
    if (!nativeColorActive(extra)) {
        uint bits=extra.sampling.x;
        uint w,h,layers,levels;
        paint.GetDimensions(0,w,h,layers,levels);
        float2 st=textureUV(uv,extra,bits);
        base=samplerLevel(paint,float3(st,materials[packet.z].x),uint2(w,h),bits,0,(bits&16u)!=0);
        if (!alpha) base.a=1;
        base*=vertexTint(a,b,c,bary);
    }
    // A raw edit can author metallic alongside an independently sampled F0.
    if (!nativeSurfaceActive(extra)) {
        uint bits=extra.sampling.y&4095u;
        uint w,h,layers,levels;
        surfaceMap.GetDimensions(0,w,h,layers,levels);
        float2 st=textureUV(uv,extra,bits);
        metal=samplerLevel(surfaceMap,float3(st,materials[packet.z].x),uint2(w,h),bits,0,(bits&16u)!=0).a;
    }
    float3 normal=cross(vertexPosition(b)-vertexPosition(a),vertexPosition(c)-vertexPosition(a));
    normal=instanceNormal(instances[packet.y],normal);
    if (alpha && nativeColorActive(extra) && nativeHalo(extra)!=1) {
        float3 n=asfloat(vertexStream.Load3(40*a+12))*bary.x+asfloat(vertexStream.Load3(40*b+12))*bary.y+
                 asfloat(vertexStream.Load3(40*c+12))*bary.z;
        base.a*=angularOpacity(extra,instanceNormal(instances[packet.y],n),direction);
    }
    float edge=1-saturate(abs(dot(normal,direction)));
    float f=edge*edge*edge*edge*edge;
    float ratio=(ior-1)/(ior+1);
    // Match the material bounds used by the filtered surface path
    // before calculating transmission on a zero-footprint segment.
    coat=saturate(coat);
    transmission=saturate(transmission)*(1-saturate(strength));
    metal=saturate(metal);
    sheen=opticalFraction(sheen);
    interference.a=saturate(interference.a);
    filmDepth=saturate(filmDepth);
    float3 f0=specular ? transportFraction(surface.rgb) : float3(ratio*ratio);
    float4 reflectance=(mask&1u)!=0 ? weightedReflectance(dielectric,ior,mask) : float4(0);
    if (reflectance.a>0) f0=reflectance.rgb;
    float depth=lerp(interference.y,interference.z,filmDepth);
    float3 opticalFilm=float3(interference.x,depth,depth>0 ? interference.a : 0);
    float3 pass=transmittedFraction(1-edge,f0,reflectance,opticalFilm,sheen,base.rgb,throughTint);
    float3 through=(1-metal)*transmission*pass*(1-coat*(0.04+0.96*f));
    if (thickness>0 && !measured) {
        float distance=worldThickness(instances[packet.y].normal,direction,thickness);
        through*=volumeTransmittance(opticalFactor(extra,1),distance);
    }
    return materials[packet.z].z>0 ? lerp(float3(1),through,saturate(base.a)) : through;
}
// The default accepts arbitrary interleaved opaque and masked materials.
// Opaque-only assets specialize the candidate path out at pipeline creation.
[vk::constant_id(2701)]
const uint opaqueQueries = 0;
#ifdef COSMIC_SOFTWARE
#include "SoftwareTrace.slang"
#else
[[vk::binding(0, 3)]] RaytracingAccelerationStructure rayWorld;

// The low instance contribution bit marks panes. The upper bits
// restore draw-local triangle IDs across rigid BLAS partitions.

[noinline]
RayContact traceSurface(float3 start, float3 direction, float tMin, float tMax, uint mask,uint interior=0xffffffffu) {
    RayContact hit = { tMax, 0xffffffffu, 0, float2(0), false };
    if (!usableRay(start,direction,tMin,tMax)) return hit;
    RayDesc ray;
    ray.Origin = start;
    ray.TMin = tMin;
    ray.Direction = direction;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(rayWorld, opaqueQueries != 0 ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_NONE, mask, ray);
    while (query.Proceed()) {
        // Coverage candidates include masks and single-sided materials.
        if (opaqueQueries == 0 && query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            coveredRayHit(query.CandidateInstanceID(),query.CandidatePrimitiveIndex() +
                (query.CandidateInstanceContributionToHitGroupIndex() >> 1),query.CandidateTriangleBarycentrics(),
                query.CandidateObjectRayDirection(),interior))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        hit.t = query.CommittedRayT();
        uint meta = query.CommittedInstanceContributionToHitGroupIndex();
        hit.pane = (meta & 1u) != 0;
        hit.packet = query.CommittedInstanceID();
        hit.triangle = query.CommittedPrimitiveIndex() + (meta >> 1);
        hit.barycentric = query.CommittedTriangleBarycentrics();
    }
    return hit;
}

[noinline]
uint blockerTag(float3 start, float3 direction, float tMax, out uint packet) {
    packet = 0xffffffffu;
    if (!usableRay(start,direction,0.0001,tMax)) return 0;
    RayDesc ray;
    ray.Origin = start;
    ray.TMin = 0.0001;
    ray.Direction = direction;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(rayWorld, opaqueQueries != 0 ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_NONE, transportMask, ray);
    while (query.Proceed()) {
        // Coverage candidates include masks and single-sided materials.
        if (opaqueQueries == 0 && query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            coveredRayHit(query.CandidateInstanceID(),query.CandidatePrimitiveIndex() +
                (query.CandidateInstanceContributionToHitGroupIndex() >> 1),query.CandidateTriangleBarycentrics(),
                query.CandidateObjectRayDirection()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING) return 0;
    packet = query.CommittedInstanceID();
    return (query.CommittedInstanceContributionToHitGroupIndex() & 1u) != 0 ? 2 : 1;
}

#endif

// Hits on the glass-only mask are ordered along a narrow segment.
// Normals come from the transformed triangle plane, including shear.
[noinline]
float2 hitPane(RayContact hit, float3 direction, out float3 face) {
    uint4 packet = drawPackets[hit.packet];
    uint first = packet.x + 3u*hit.triangle;
    float3 a = vertexPosition(indexStream[first]);
    float3 b = vertexPosition(indexStream[first+1]);
    float3 c = vertexPosition(indexStream[first+2]);
    float3 local = cross(b-a,c-a);
    face = instanceNormal(instances[packet.y],local);
    if (dot(face,direction) > 0) face = -face;
    return paneResponse(materials[packet.z],dot(face,direction));
}

// A first-hit query returns immediately in the common cases (opaque
// blocker or empty segment). Only when it reports a pane do we need to
// resolve the ordered intersections and a product of transmittances.
#ifdef COSMIC_CAPTURE_CARDS
bool variableOccluder(uint packet);
#endif

[noinline]
float3 beamColor(float3 start, float3 direction, float maximum, out bool potential, out bool binary) {
    // Only a miss or an opaque first hit can be replayed as one bit.
    // Fractional pane visibility requires the complete integration.
    binary = false;
    // Conservatively retain clear, transmissive and movable connections.
    // Only an opaque stationary hit proves this segment cannot light the
    // same receiver again while only deformable vertices are changing.
    potential = true;
    if (maximum <= 0.0001) return 1;
    float3 total = 1;
    float minimum = 0.0001;
    float previous=0;
    RayVolumes media=(RayVolumes)0;
#ifdef COSMIC_SOFTWARE
    // Keep a single nested BVH traversal in the compiled loop. The
    // first probe can stop at any occluder. Only glass requires a
    // second pass in depth order, starting at the original origin.
    [loop] for (uint j = 0; j <= maxPaneEvents; ++j) {
        RayContact hit = traverse(start,direction,minimum,maximum,transportMask,j == 0,interiorSlot(media));
        if (j == 0 && hit.valid() && (hit.pane || transmissionPacket(hit.packet))) continue;
#else
    uint blocker;
    uint tag = blockerTag(start,direction,maximum,blocker);
    if (tag==1 && transmissionPacket(blocker)) tag=2;
    if (tag != 2u) {
#ifdef COSMIC_CAPTURE_CARDS
        if (tag == 1u) potential = variableOccluder(blocker);
        binary = true;
#endif
        return tag == 0 ? 1 : 0;
    }
    [loop] for (uint j = 0; j < maxPaneEvents; ++j) {
        RayContact hit = traceSurface(start,direction,minimum,maximum,transportMask,interiorSlot(media));
#endif
        if (volumeTransport() && media.depth>0) total*=segmentColor(media,hit.t-previous);
        previous=hit.t;
        if (!hit.valid()) return total;
        if (transmissionPacket(hit.packet)) {
            total *= transmittedBeam(hit,direction,true);
            if (volumeTransport() && closedVolume(volumeData(hit.packet))) crossBoundary(media,hit.packet);
            minimum=asfloat(asuint(hit.t)+1u);
            if (minimum>=maximum || !any(total>0)) return total;
            continue;
        }
        if (!hit.pane) {
#ifdef COSMIC_CAPTURE_CARDS
            // A fixed opaque hit blocks this segment even behind glass.
            potential = variableOccluder(hit.packet);
#endif
            return 0;
        }
        float3 face;
        total *= hitPane(hit,direction,face).y;
        minimum = hit.t+0.0001;
        if (minimum >= maximum || !any(total > 0)) return total;
    }
    return 0;
}

[noinline]
float3 beamColor(float3 start,float3 direction,float maximum) {
    bool potential,binary;
    return beamColor(start,direction,maximum,potential,binary);
}

// Scalar visibility caches hold projected light energy. Retain all RGB
// components along camera, emitter and reference paths.
float beamVisibility(float3 start,float3 direction,float maximum,out bool potential,out bool binary) {
    float3 value=beamColor(start,direction,maximum,potential,binary);
    return transmissiveMaterials!=0 ? dot(value,float3(.2126,.7152,.0722)) : value.r;
}

float beamVisibility(float3 start, float3 direction, float maximum, out bool potential) {
    bool stable;
    return beamVisibility(start,direction,maximum,potential,stable);
}

float beamVisibility(float3 start, float3 direction, float maximum) {
    bool potential;
    return beamVisibility(start,direction,maximum,potential);
}

#include "Sampling.slang"

// For a straight shadow edge, spreading the disk points apart reduces
// the integrated squared visibility error across edge positions and angles.
// At fixed radii, choose angles that maximize the sum of pairwise distances.
// Rotate the whole pattern per pixel and frame.
float diskAzimuth(uint i, uint count) {
    if (count == 2) return .5*i;
    if (count == 4) return float4(0,.494835,.228428,.773904)[i&3u];
    if (count == 8) {
        float4 angles = i < 4 ? float4(0,.370672,.752651,.618621)
                             : float4(.242417,.080054,.469324,.884738);
        return angles[i&3u];
    }
    return float(i)*0.38196601125;
}

// Project stratified points on the source disk. The direct BRDF is evaluated
// at its center. Angular variation of visibility gives contact hardening.
[noinline]
float3 sourceColor(float3 origin, float3 axis, float radiusOverDistance, float reach,
                       float rotation, uint sampleCount, out bool potential, bool distribute = false, uint priorExtreme = 0,
                       float3 face = 0, float3 normal = 0) {
    potential = false;
    float3 u = tangentAxis(axis);
    float3 v = cross(axis, u);
    float3 visible = 0;
#ifdef COSMIC_SOFTWARE
    [loop]
#endif
    for (uint j = 0; j < sampleCount; ++j) {
        // For four-sample moving cards, test the two outer points first.
        // Confirm a prior fully blocked (1) or open (2) estimate before
        // terminating. Any disagreement traces the remaining points.
        uint i = priorExtreme != 0 ? (j^2u) : j;
        float offset = distribute ? diskAzimuth(i,sampleCount) : float(i)*0.38196601125;
        float angle = 6.283185307 * (rotation + offset);
        float radius = radiusOverDistance * sqrt((float(i) + 0.5) / float(sampleCount));
        // A projected radius is sin(theta). Preserve the specified
        // angular radius even for large disks.
        float3 direction = axis * sqrt(max(0,1-radius*radius)) + (cos(angle)*u+sin(angle)*v)*radius;
        // A ray below either horizon cannot carry front-side light.
        // Include it in the denominator even at an open mesh boundary.
        if (dot(face,direction) < 0 || dot(normal,direction) < 0) continue;
        bool open,binary;
        visible += beamColor(origin,direction,reach,open,binary);
        potential = potential || open;
        if (priorExtreme != 0 && j == 1 && all(visible == float(2*(priorExtreme-1)))) return visible*.5;
    }
    return visible / float(sampleCount);
}

float sourceVisibility(float3 origin,float3 axis,float radiusOverDistance,float reach,
                       float rotation,uint sampleCount,out bool potential,bool distribute=false,uint priorExtreme=0,
                       float3 face=0,float3 normal=0) {
    float3 value=sourceColor(origin,axis,radiusOverDistance,reach,rotation,sampleCount,potential,distribute,priorExtreme,face,normal);
    return transmissiveMaterials!=0 ? dot(value,float3(.2126,.7152,.0722)) : value.r;
}

float sourceVisibility(float3 origin, float3 axis, float radiusOverDistance, float reach,
                       float rotation, uint sampleCount) {
    bool potential;
    return sourceVisibility(origin,axis,radiusOverDistance,reach,rotation,sampleCount,potential);
}
