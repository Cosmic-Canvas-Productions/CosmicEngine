#pragma once

// World-space, one-sided Lambertian surfaces. Mesh sources store the
// equivalent isotropic intensity I = total emitted flux / (4 pi).
// Radiance is Le = 4 I / A for total area A. Shadowing by other triangles,
// including the rest of the fixture, is evaluated explicitly.
struct LightTriangle {
    float3 a;
    float threshold;
    float3 u;
    uint alternate;
    float3 v;
    uint paintIndex;
};
// Triangles occupy the prefix of this buffer. Raster-only views can
// append stackless hierarchy nodes. Optional UV/tint records follow both.
struct EmitterRecord {
    uint4 a, b, c;
};
[[vk::binding(3,1)]] StructuredBuffer<EmitterRecord> emittingRecords;

LightTriangle emitterTriangle(uint index) {
    EmitterRecord r = emittingRecords[index];
    LightTriangle t = {asfloat(r.a.xyz),asfloat(r.a.w),asfloat(r.b.xyz),r.b.w,asfloat(r.c.xyz),r.c.w};
    return t;
}

[vk::constant_id(2704)]
const uint sourceMode = 0;
bool meshSource(PointSource source) {
    return sourceMode == 2 || (sourceMode == 0 && source.triangles != 0);
}

bool mobileSource(PointSource source) {
    return !meshSource(source) && source.normalY.y > 0;
}

// Conservative angular test for the full spherical source. A moving
// source can leave an afterimage anywhere in either frame's footprint.
bool insideLight(float3 p, float4 source, float4 cone, float radius) {
    float3 delta = p-source.xyz;
    float d2 = dot(delta,delta);
    if (source.w > 0 && d2 >= source.w*source.w) return false;
    if (cone.w == 0 || d2 <= radius*radius) return true;
    float inv = rsqrt(d2);
    float3 chord = delta*inv-cone.xyz;
    float bound = sqrt(cone.w)+radius*inv+1e-5;
    return .5*dot(chord,chord) <= bound*bound;
}

bool movingLightAt(float3 p) {
    [unroll] for (uint word = 0; word < 2; ++word) {
        uint changed = grid[0].moving[word];
        [loop] while (changed != 0) {
            uint index = firstbitlow(changed)+32*word;
            changed &= changed-1;
            PointSource light = sourceAt(index);
            float r = light.intensityRadius.w;
            if (insideLight(p,light.positionRange,light.normalX,r) ||
                insideLight(p,light.normalZ,light.plane,r)) return true;
        }
    }
    return false;
}

// Mesh projection data and a spotlight's directional profile are mutually
// exclusive. The CPU zeros both fields for isotropic spherical sources.
bool spotSource(PointSource source) {
    return !meshSource(source) && source.normalX.w > 0;
}

float angularPower(PointSource source, float3 l) {
    return spotSource(source) ? spotWeight(source,l) : 1;
}

// Give every potentially illuminated spherical cap nonzero selection
// probability. A receiver outside the central cone may see the rim.
float spotImportance(PointSource source, float3 l, float size) {
    if (!spotSource(source)) return 1;
    float3 chord = l+source.normalX.xyz;
    float halfChord2 = .5*dot(chord,chord);
    float bound = sqrt(source.normalX.w)+size+1e-5;
    if (halfChord2 > bound*bound) return 0;
    return max(.0125,spotWeight(source,l));
}

#include "EmitterShapes.slang"

// Uniform solid angle of a finite spherical emitter with radiance
// I f(-l)/(pi r^2). The area-to-solid-angle conversion cancels r^2.
SphereSample sampleSphere(PointSource source, float3 delta, float d2, float2 uv) {
    if (emitterShape(source) != 0) return sampleExtended(source,delta,d2,uv);
    float r = source.intensityRadius.w, d = sqrt(d2);
    float sin2 = min(1.0,r*r/d2);
    float cap = sin2/(1+sqrt(1-sin2));
    SphereSample s;
    s.inversePdf = 6.283185307*cap;
    s.direction = capDirection(delta/d,cap,uv);
    float h = cap*uv.x;
    s.reach = max(0,d*(1-h)-sqrt(max(0,r*r-d2*h*(2-h))));
    float fade = distanceWeight(source,d);
    s.gain = angularPower(source,s.direction)*((2*fade)/((2-cap)*max(d2,r*r)));
    return s;
}

float rangeFade(PointSource light, float3 p) {
    float radius = light.positionRange.w;
    return 1 - smoothstep(0.8*radius,radius,length(light.positionRange.xyz-p));
}

float3 emittedRadiance(PointSource light) {
    return light.intensityRadius.rgb * (4/light.area);
}

// Primary hits use the owning instance, independent of packet reordering
// by visibility culling. Code zero denotes a back face or disabled source.
uint emitterCode(uint slot,uint material) {
    for (uint i = 0; i < uint(grid[0].skyFrame.z); ++i) {
        PointSource source = sourceAt(i);
        if (meshSource(source) && source.owner == slot &&
            (source.emitterMaterial == 0xffffffffu || source.emitterMaterial == material)) return i+1;
    }
    return 0;
}

[noinline]
float3 emitterTexel(PointSource source,float2 uv,float3 tint) {
    uint index=source.emitterMaterial;
    float layer=materials[index].x;
    return source.textureScale*tint*materialBase(layer,uv.xyxy,float4(0),float4(0),materialExtras(index)).rgb;
}

float3 emitterTint(uint2 packed) {
    return float3(packed.x & 65535u,packed.x >> 16,packed.y & 65535u)*(1.0/65535);
}

[noinline]
float3 emitterRadianceAt(PointSource source,LightTriangle t,float2 barycentric) {
    if (source.textureScale<=0 || t.paintIndex==0) return emittedRadiance(source);
    EmitterRecord face=emittingRecords[source.firstPaint+t.paintIndex-1u];
    float3 w=float3(1-barycentric.x-barycentric.y,barycentric);
    float2 uv=asfloat(face.a.xy)*w.x + asfloat(face.b.xy)*w.y + asfloat(face.c.xy)*w.z;
    float3 tint=emitterTint(face.a.zw)*w.x + emitterTint(face.b.zw)*w.y + emitterTint(face.c.zw)*w.z;
    return emitterTexel(source,uv,tint);
}

[noinline]
float3 visibleEmitter(uint code,float3 tint) {
    if (code == 0 || code > uint(grid[0].skyFrame.z)) return 0;
    PointSource source=sourceAt(code-1);
    return exposed(source.textureScale>0 ? tint*source.textureScale : emittedRadiance(source));
}

struct MeshSample {
    float3 position;
    float3 normal;
    float3 direction;
    float reach;
    float pdf;
    float3 light; // emitted radiance / solid-angle PDF, including range fade
};

[noinline]
MeshSample sampleEmitter(PointSource source, float3 p, float2 uv) {
    MeshSample hit = (MeshSample)0;
    // Mix triangle groups by projected area, including a small positive
    // floor for noncoplanar patches. The reference samples strictly by
    // area so its reverse MIS density at a BSDF hit is path-independent.
    float inverseAreaPDF = source.area;
    uint first = 0, count = source.triangles;
    if (source.ends.x != 0) {
        float4 areas = float4(source.area - dot(source.areas,float4(1)),source.areas.xyz);
        float4 weights = areas;
        float tail = source.areas.w;
#ifndef COSMIC_REFERENCE
        float3 v = p-source.positionRange.xyz;
        float extent = max(length(v),0.25*source.intensityRadius.w);
        float4 facing = v.x*source.normalX + v.y*source.normalY + v.z*source.normalZ + source.plane;
        weights = max(0,facing) + areas*(0.002*extent);
        tail *= 0.25*extent;
#endif
        float4 cdf = weights;
        cdf.y += cdf.x;
        cdf.z += cdf.y;
        cdf.w += cdf.z;
        float sum = cdf.w + tail;
        float choose = min(uv.x*sum,asfloat(asuint(sum)-1u));
        float low = cdf.w, weight = tail, area = source.areas.w;
        first = source.ends.w;
        uint end = source.triangles;
        [unroll] for (int k = 3; k >= 0; --k) {
            if (choose < cdf[k]) {
                low = k == 0 ? 0 : cdf[max(0,k-1)];
                first = k == 0 ? 0 : source.ends[max(0,k-1)];
                end = source.ends[k];
                weight = weights[k];
                area = areas[k];
            }
        }
        count = end-first;
        if (count == 0 || weight <= 0) return hit;
        uv.x = saturate((choose-low)/weight);
#ifndef COSMIC_REFERENCE
        inverseAreaPDF = (area*sum)/weight;
#endif
    }
    float slot = uv.x * count;
    uint index = min(uint(slot),count-1);
    LightTriangle t = emitterTriangle(source.first+first+index);
    // Remap the alias decision to a uniform residual instead of spending
    // a third dimension on the point within the chosen triangle.
    float x = slot-index;
    if (x < t.threshold || t.threshold >= 1) x /= t.threshold;
    else {
        x = (x-t.threshold)/(1-t.threshold);
        t = emitterTriangle(source.first+first+min(t.alternate,count-1));
    }
    // A folded square is uniform in area and avoids a singular vertex.
    float2 b = float2(saturate(x),uv.y);
    if (b.y > b.x) { b.x *= 0.5; b.y -= b.x; }
    else { b.y *= 0.5; b.x -= b.y; }
    hit.position = t.a + b.x*t.u + b.y*t.v;
    hit.normal = normalize(cross(t.u,t.v));
    float3 delta = hit.position-p;
    float d2 = dot(delta,delta);
    if (d2 < 1e-12) return hit;
    hit.reach = sqrt(d2);
    hit.direction = delta/hit.reach;
    float cosine = -dot(hit.normal,hit.direction);
    if (cosine <= 0) return hit;
    hit.pdf = d2 / (inverseAreaPDF*cosine);
    hit.light = emitterRadianceAt(source,t,b)*(rangeFade(source,p)/hit.pdf);
    return hit;
}

#ifdef COSMIC_RAY_QUERY
float3 hitEmission(PointSource source,RayContact hit) {
    if (source.textureScale<=0) return emittedRadiance(source);
    uint first=drawPackets[hit.packet].x+3u*hit.triangle;
    uint a=indexStream[first],b=indexStream[first+1],c=indexStream[first+2];
    float3 w=float3(1-hit.barycentric.x-hit.barycentric.y,hit.barycentric);
    float2 uv=asfloat(vertexStream.Load2(40*a+24))*w.x+asfloat(vertexStream.Load2(40*b+24))*w.y+
              asfloat(vertexStream.Load2(40*c+24))*w.z;
    return emitterTexel(source,uv,vertexTint(a,b,c,w).rgb);
}

// The original winding, including a mirrored object transform, decides
// which side emits. Evaluate it identically for panes and direct light.
uint frontEmitter(RayContact hit, float3 direction) {
    uint4 packet = drawPackets[hit.packet];
    if (materials[packet.z].y != 5) return 0;
    uint code = emitterCode(packet.y,packet.z);
    if (code == 0) return 0;
    uint i = packet.x + 3*hit.triangle;
    float3 a = vertexPosition(indexStream[i]);
    float3 b = vertexPosition(indexStream[i+1]);
    float3 c = vertexPosition(indexStream[i+2]);
    float3 u = mul(instances[packet.y].world,float4(b-a,0)).xyz;
    float3 v = mul(instances[packet.y].world,float4(c-a,0)).xyz;
    return dot(cross(u,v),direction) < 0 ? code : 0;
}

// Offset both endpoints toward the open segment. A shadow ray must
// stop before its own emitting triangle. A zero length is visible.
float emitterSegment(float3 origin, MeshSample point, out float3 direction) {
    float3 toLight = point.position + 0.00005*point.normal - origin;
    float distance = length(toLight);
    direction = toLight / max(distance,0.0002);
    return distance > 0.0002 ? distance-0.00005 : 0;
}

[noinline]
bool emitterVisible(float3 origin, inout MeshSample point, out bool potential, out bool binary) {
    float3 direction;
    float maximum = emitterSegment(origin,point,direction);
    float visibility = beamVisibility(origin,direction,maximum,potential,binary);
    point.light *= visibility;
    return visibility > 0;
}

[noinline]
bool emitterVisible(float3 origin, inout MeshSample point, out bool potential) {
    bool binary;
    return emitterVisible(origin,point,potential,binary);
}

[noinline]
bool emitterVisible(float3 origin, inout MeshSample point) {
    bool potential;
    return emitterVisible(origin,point,potential);
}
#endif

// Stratification used by the direct raster and static cache passes.
// The streaming reservoir and path tracer instead sample over frames.
float2 emitterSequence(uint i, uint n, float2 offset) {
    return frac(float2((i+0.5)/float(n),i*0.61803398875)+offset);
}

#ifdef COSMIC_RAY_QUERY
// The geometric offset belongs only to the origin. Connect the new
// origin to the sampled point on the source, preserving the original
// direction and distance for the BRDF, light density and medium.
float sphereSegment(float3 p, float3 origin, float3 l, float reach, out float3 beam) {
    float3 segment = l*reach - (origin-p);
    float distance = length(segment);
    beam = segment/max(distance,.0001);
    return reach > 0 && dot(segment,l) > 0 ? distance : 0;
}

[noinline]
float sphereVisibility(float3 p, float3 origin, float3 l, float reach, out bool potential) {
    float3 beam;
    float maximum = sphereSegment(p,origin,l,reach,beam);
    return beamVisibility(origin,beam,maximum,potential);
}

[noinline]
float sphereVisibility(float3 p, float3 origin, float3 l, float reach) {
    bool potential;
    return sphereVisibility(p,origin,l,reach,potential);
}

// When the whole lamp is above the horizon, sample its orthographic
// projection onto the receiver. The silhouette circle projects to an
// ellipse. Uniform area on it draws directions in proportion to n.l,
// so unoccluded diffuse irradiance stays exact at every sample count.
float3 projectedSphere(float3 n, float3 axis, float d, float sin2, float2 uv, out float reach) {
    float cosine = sqrt(1-sin2);
    float3 u = tangentAxis(axis), v = cross(axis,u);
    float angle = 6.283185307*uv.y;
    float3 disk = axis*cosine + (u*cos(angle)+v*sin(angle))*sqrt(sin2*uv.x);
    // Lift the disk along n onto the unit hemisphere. Use 1-|disk|^2
    // in factored form so tiny lamps still have a finite depth.
    float z = dot(n,disk);
    float gap = sin2*(1-uv.x);
    float lift = gap / max(1e-12,sqrt(z*z+gap)+z);
    // Solve for the near intersection. axis.l = cosine + h.
    float h = lift*dot(n,axis);
    reach = d*max(0,cosine+h-sqrt(h*(2*cosine+h)));
    return disk + n*lift;
}

[noinline]
float3 sphereTransmission(float3 p, float3 origin, float3 n, float3 axis, float d, float sin2,
                          uint count, float2 offset, float3 shadowColor, out bool potential) {
    float3 sum = 0;
    potential = false;
#ifdef COSMIC_SOFTWARE
    [loop]
#endif
    for (uint j = 0; j < count; ++j) {
        float reach;
        float3 l = projectedSphere(n,axis,d,sin2,emitterSequence(j,count,offset),reach);
        bool open;
        sum += shadowResponse(shadowColor,sphereVisibility(p,origin,l,reach,open))*pathBeam(p,l,reach);
        potential = potential || open;
    }
    return sum/count;
}
#endif
