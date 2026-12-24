#pragma once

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

// CameraFrame clips against planes normal to the optical axis. Ray
// traversal measures metres along a normalized, possibly off-axis ray.
float2 cameraInterval(float3 forward, float3 direction) {
    return float2(.05,150.0) / max(1e-6,dot(forward,direction));
}

#include "Coverage.slang"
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

RayContact traceSurface(float3 start, float3 direction, float tMin, float tMax, uint mask) {
    RayDesc ray;
    ray.Origin = start;
    ray.TMin = tMin;
    ray.Direction = direction;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(rayWorld, opaqueQueries != 0 ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_NONE, mask, ray);
    while (query.Proceed()) {
        // Only instances with a coverage map are marked non-opaque.
        if (opaqueQueries == 0 && query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            coveredHit(query.CandidateInstanceID(),query.CandidatePrimitiveIndex() +
                       (query.CandidateInstanceContributionToHitGroupIndex() >> 1),query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    RayContact hit = { tMax, 0xffffffffu, 0, float2(0), false };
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

uint blockerTag(float3 start, float3 direction, float tMax, out uint packet) {
    packet = 0xffffffffu;
    RayDesc ray;
    ray.Origin = start;
    ray.TMin = 0.0001;
    ray.Direction = direction;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(rayWorld, opaqueQueries != 0 ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_NONE, transportMask, ray);
    while (query.Proceed()) {
        // Only instances with a coverage map are marked non-opaque.
        if (opaqueQueries == 0 && query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            coveredHit(query.CandidateInstanceID(),query.CandidatePrimitiveIndex() +
                       (query.CandidateInstanceContributionToHitGroupIndex() >> 1),query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING) return 0;
    packet = query.CommittedInstanceID();
    return (query.CommittedInstanceContributionToHitGroupIndex() & 1u) != 0 ? 2 : 1;
}

#endif

// Hits on the glass-only mask are ordered along a narrow segment.
// Normals come from the transformed triangle plane, including shear.
float2 hitPane(RayContact hit, float3 direction, out float3 face) {
    uint4 packet = drawPackets[hit.packet];
    uint first = packet.x + 3u*hit.triangle;
    float3 a = vertexPosition(indexStream[first]);
    float3 b = vertexPosition(indexStream[first+1]);
    float3 c = vertexPosition(indexStream[first+2]);
    float3 local = cross(b-a,c-a);
    face = normalize(mul(instances[packet.y].normal,float4(local,0)).xyz);
    if (dot(face,direction) > 0) face = -face;
    return paneResponse(materials[packet.z],dot(face,direction));
}

// A first-hit query returns immediately in the common cases (opaque
// blocker or empty segment). Only when it reports a pane do we need to
// resolve the ordered intersections and a product of transmittances.
#ifdef COSMIC_CAPTURE_CARDS
bool variableOccluder(uint packet);
#endif

float beamVisibility(float3 start, float3 direction, float maximum, out bool potential, out bool binary) {
    // Only a miss or an opaque first hit can be replayed as one bit.
    // Fractional pane visibility requires the complete integration.
    binary = false;
    // Conservatively retain clear, transmissive and movable connections.
    // Only an opaque stationary hit proves this segment cannot light the
    // same receiver again while only deformable vertices are changing.
    potential = true;
    if (maximum <= 0.0001) return 1;
    float total = 1;
    float minimum = 0.0001;
#ifdef COSMIC_SOFTWARE
    // Keep a single nested BVH traversal in the compiled loop. The
    // first probe can stop at any occluder. Only glass requires a
    // second pass in depth order, starting at the original origin.
    [loop] for (uint j = 0; j <= maxPaneEvents; ++j) {
        RayContact hit = traverse(start,direction,minimum,maximum,transportMask,j == 0);
        if (j == 0 && hit.valid() && hit.pane) continue;
#else
    uint blocker;
    uint tag = blockerTag(start,direction,maximum,blocker);
    if (tag != 2u) {
#ifdef COSMIC_CAPTURE_CARDS
        if (tag == 1u) potential = variableOccluder(blocker);
        binary = true;
#endif
        return tag == 0 ? 1 : 0;
    }
    [loop] for (uint j = 0; j < maxPaneEvents; ++j) {
        RayContact hit = traceSurface(start,direction,minimum,maximum,transportMask);
#endif
        if (!hit.valid()) return total;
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
        if (minimum >= maximum || total <= 0) return total;
    }
    return 0;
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
float sourceVisibility(float3 origin, float3 axis, float radiusOverDistance, float reach,
                       float rotation, uint sampleCount, out bool potential, bool distribute = false, uint priorExtreme = 0,
                       float3 face = 0, float3 normal = 0) {
    potential = false;
    float3 u = tangentAxis(axis);
    float3 v = cross(axis, u);
    float visible = 0;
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
        bool open;
        visible += beamVisibility(origin,direction,reach,open);
        potential = potential || open;
        if (priorExtreme != 0 && j == 1 && visible == float(2*(priorExtreme-1))) return visible*.5;
    }
    return visible / float(sampleCount);
}

float sourceVisibility(float3 origin, float3 axis, float radiusOverDistance, float reach,
                       float rotation, uint sampleCount) {
    bool potential;
    return sourceVisibility(origin,axis,radiusOverDistance,reach,rotation,sampleCount,potential);
}
