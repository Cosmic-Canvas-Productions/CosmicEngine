#pragma once
#include "GeometryStreams.slang"

[[vk::binding(0, 3)]] ByteAddressBuffer instanceTree;
[[vk::binding(23, 3)]] ByteAddressBuffer meshTrees;

struct SoftwareRay {
    float3 o, d, inv;
    float minimum;
};

SoftwareRay makeRay(float3 o, float3 d, float minimum) {
    SoftwareRay ray;
    ray.o = o;
    ray.d = d;
    // Keep parallel slabs finite when the origin lies on a box face.
    ray.inv = select(abs(d) < 1e-25, select(d < 0, float3(-1e25), float3(1e25)), rcp(d));
    ray.minimum = minimum;
    return ray;
}

struct TreeEntry {
    float near;
    uint first, count;
};

TreeEntry intersectBox(SoftwareRay ray, uint4 lo, uint4 hi) {
    float3 a = (asfloat(lo.xyz) - ray.o) * ray.inv;
    float3 b = (asfloat(hi.xyz) - ray.o) * ray.inv;
    float3 small = min(a,b), large = max(a,b);
    float near = max(ray.minimum,max(small.x,max(small.y,small.z)));
    float far = min(large.x,min(large.y,large.z));
    // Expand against roundoff at shared child bounds and flat triangles.
    TreeEntry result = {near <= far * 1.000002 + 1e-7 ? near : 3.402823e38, lo.w, hi.w};
    return result;
}

TreeEntry worldEntry(SoftwareRay ray, uint node) {
    uint address = 16 + node*32;
    return intersectBox(ray,instanceTree.Load4(address),instanceTree.Load4(address+16));
}

// A regular ray is transformed by the inverse rows once. When no
// inverse exists the same three rows carry the forward transform.
struct RaySpace {
    float4 x,y,z;
    bool projected;

    float3 point(float3 p) {
        float4 v=float4(p,1);
        return float3(dot(x,v),dot(y,v),dot(z,v));
    }
    float3 extent(float3 r) {
        return float3(dot(abs(x.xyz),r),dot(abs(y.xyz),r),dot(abs(z.xyz),r));
    }
    float3 vertex(uint index) {
        float3 p=vertexPosition(index);
        return projected ? point(p) : p;
    }
};

TreeEntry meshEntry(SoftwareRay ray, uint node, RaySpace space) {
    uint address = node*32;
    uint4 lo=meshTrees.Load4(address), hi=meshTrees.Load4(address+16);
    if (space.projected) {
        float3 center=.5*asfloat(lo.xyz)+.5*asfloat(hi.xyz);
        float3 radius=.5*asfloat(hi.xyz)-.5*asfloat(lo.xyz);
        float3 p=space.point(center), r=space.extent(radius);
        // Expand only the search envelope against float rounding.
        float3 pad=2e-6*(1+space.extent(abs(center))+r+abs(float3(space.x.w,space.y.w,space.z.w)));
        lo.xyz=asuint(p-r-pad);
        hi.xyz=asuint(p+r+pad);
    }
    return intersectBox(ray,lo,hi);
}

struct Shear {
    uint x,y,z;
    float3 scale;
};

Shear shearFrame(float3 d) {
    float3 major = abs(d);
    uint k = major.x > major.y ? 0u : 1u;
    if (major.z > major[k]) k = 2;
    Shear s;
    s.z = k;
    s.x = k == 2 ? 0 : k+1;
    s.y = k == 0 ? 2 : k-1;
    s.scale = float3(d[s.x],d[s.y],1) / d[k];
    return s;
}

float3 projectTrianglePoint(float3 p, Shear s) {
    precise float2 xy = float2(p[s.x],p[s.y]) - s.scale.xy * p[s.z];
    return float3(xy, p[s.z] * s.scale.z);
}

float edgeFunction(float2 a, float2 b) {
    // A fused multiply-add can round one side of an edge differently
    // from its reverse. Evaluate both orders and subtract. This gives
    // opposite signs even on a diagonal through the center of the pixel.
    // The common factor of two cancels in the barycentric division.
    float ab = mad(a.x,b.y,-a.y*b.x);
    float ba = mad(b.x,a.y,-b.y*a.x);
    return ab-ba;
}

// Woop, Benthin and Wald's dominant-axis shear. Both windings are
// accepted. Barycentrics correspond to the original indexed triangle.
bool intersectTriangle(SoftwareRay ray, Shear s, uint first, RaySpace space, inout RayContact hit) {
    float3 a = projectTrianglePoint(space.vertex(indexStream[first]) - ray.o, s);
    float3 b = projectTrianglePoint(space.vertex(indexStream[first+1]) - ray.o, s);
    float3 c = projectTrianglePoint(space.vertex(indexStream[first+2]) - ray.o, s);
    float3 edges = float3(edgeFunction(b.xy,c.xy),edgeFunction(c.xy,a.xy),edgeFunction(a.xy,b.xy));
    if (any(edges < 0) && any(edges > 0)) return false;
    float determinant = edges.x + edges.y + edges.z;
    if (determinant == 0) return false;
    float distance = dot(edges,float3(a.z,b.z,c.z)) / determinant;
    if (!(distance >= ray.minimum && distance < hit.t)) return false;
    hit.t = distance;
    hit.barycentric = edges.yz / determinant;
    return true;
}

// A trail bit names each still-pending sibling on the current path.
// Cache the four most recent choices in registers. A deeper backlog
// spills only bits, never a private array per invocation. On overflow
// we can reconstruct a node by following the exact same choices from
// the root, without tracing or retesting any completed subtree.
struct RayTrail {
    uint pending, route, depth;
    uint4 recent;

    [mutating]
    void remember(uint sibling) {
        recent = uint4(sibling+1,recent.xyz);
    }

    [mutating]
    void enter(uint first, bool left, bool both) {
        uint bit = 1u << depth;
        if (both) {
            remember(first+uint(left));
            pending |= bit;
        }
        route = left ? (route & ~bit) : (route | bit);
        ++depth;
    }

    [mutating]
    uint resume(uint root, bool mesh) {
        uint level = firstbithigh(pending);
        uint bit = 1u << level;
        pending ^= bit;
        route ^= bit;
        depth = level+1;
        uint code = recent.x;
        recent = uint4(recent.yzw,0);
        if (code != 0) return code-1;

        uint id = root;
        [loop] for (uint j = 0; j < depth; ++j) {
            uint first = mesh ? meshTrees.Load(32*id+12) : instanceTree.Load(32*id+28);
            uint child = (route>>j) & 1u;
            if ((pending & (1u<<j)) != 0) remember(first+1-child);
            id = first+child;
        }
        return id;
    }
};

bool traceMesh(SoftwareRay ray, uint4 record, uint triangleBase, RaySpace space, bool anyHit,
               inout RayContact hit,uint interior) {
    Shear shear = shearFrame(ray.d);
    RayTrail trail = (RayTrail)0;
    TreeEntry node = meshEntry(ray,record.y,space);
    for (;;) {
        if (node.near <= hit.t) {
            if (node.count == 0) {
                uint child = node.first;
                TreeEntry a = meshEntry(ray,child,space), b = meshEntry(ray,child+1,space);
                bool left = a.near <= b.near;
                trail.enter(child,left,max(a.near,b.near) <= hit.t);
                node = left ? a : b;
                continue;
            }
            for (uint j = 0; j < node.count; ++j) {
                uint triangle = meshTrees.Load(triangleBase + 4*(node.first + j));
                RayContact candidate = hit;
                if (!intersectTriangle(ray,shear,record.w+3*triangle,space,candidate)) continue;
                if (opaqueQueries == 0 && (record.z & 4u) != 0 &&
                    !coveredRayHit(record.x,triangle,candidate.barycentric,ray.d,interior)) continue;
                hit = candidate;
                hit.packet = record.x;
                hit.pane = (record.z & paneMask) != 0;
                hit.triangle = triangle;
                if (anyHit) return true;
            }
        }
        if (trail.pending == 0) break;
        node = meshEntry(ray,trail.resume(record.y,true),space);
    }
    return false;
}

RayContact traverse(float3 origin, float3 direction, float minimum, float maximum, uint mask, bool anyHit,uint interior=0xffffffffu) {
    RayContact hit = {maximum,0xffffffffu,0,float2(0),false};
    if (!usableRay(origin,direction,minimum,maximum)) return hit;
    uint4 header = instanceTree.Load4(0);
    if (header.x == 0) return hit;
    SoftwareRay worldRay = makeRay(origin,direction,minimum);
    RayTrail trail = (RayTrail)0;
    TreeEntry node = worldEntry(worldRay,0);
    for (;;) {
        if (node.near <= hit.t) {
            if (node.count == 0) {
                uint child = node.first;
                TreeEntry a = worldEntry(worldRay,child), b = worldEntry(worldRay,child+1);
                bool left = a.near <= b.near;
                trail.enter(child,left,max(a.near,b.near) <= hit.t);
                node = left ? a : b;
                continue;
            }
            uint address = header.y + 64 * node.first;
            uint4 record = instanceTree.Load4(address+48);
            if ((record.z & mask) != 0) {
                float4 x = asfloat(instanceTree.Load4(address));
                float4 y = asfloat(instanceTree.Load4(address+16));
                float4 z = asfloat(instanceTree.Load4(address+32));
                RaySpace space = {x,y,z,(record.z & 0x80000000u)!=0};
                SoftwareRay ray=worldRay;
                if (!space.projected) {
                    // No normalization. The ray parameter stays in world
                    // meters even for mirrored and nonuniform instances.
                    float3 d=float3(dot(x.xyz,direction),dot(y.xyz,direction),dot(z.xyz,direction));
                    ray=makeRay(space.point(origin),d,minimum);
                }
                if (traceMesh(ray,record,header.z,space,anyHit,hit,interior)) return hit;
            }
        }
        if (trail.pending == 0) break;
        node = worldEntry(worldRay,trail.resume(0,false));
    }
    return hit;
}

[noinline]
RayContact traceSurface(float3 start, float3 direction, float tMin, float tMax, uint mask,uint interior=0xffffffffu) {
    return traverse(start,direction,tMin,tMax,mask,false,interior);
}
