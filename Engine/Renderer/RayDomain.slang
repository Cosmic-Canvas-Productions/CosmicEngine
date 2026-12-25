#pragma once

// Skinning or interpolation can produce a non-finite ray even for finite
// vertices. Check bits before traversal, including under fast-math.
bool usableRay(float3 origin, float3 direction, float minimum, float maximum) {
    uint3 o = asuint(origin) & 0x7fffffffu;
    uint3 d = asuint(direction) & 0x7fffffffu;
    uint2 ends = asuint(float2(minimum,maximum)) & 0x7fffffffu;
    return all(max(o,d) < 0x7f800000u) && any(d != 0) &&
           all(ends <= 0x7f800000u) && minimum >= 0 && maximum >= minimum;
}

float rayEdgeExtent(float3 a) {
    return max(abs(a.x),max(abs(a.y),abs(a.z)));
}

// Initial capture and shadow replay need the same face. A skinned
// triangle can close while its bind chart remains populated. Test
// relative area in a common unit so both edge lengths stay comparable.
float3 rayPlaneNormal(float3 a, float3 b, bool posed = false) {
    if (posed) {
        float unit=max(rayEdgeExtent(a),rayEdgeExtent(b));
        if (!(unit>0 && isfinite(unit))) return 0;
        a/=unit;
        b/=unit;
    }
    float3 plane = cross(a,b);
    float area2 = dot(plane,plane);
    if (posed) {
        float edge2=max(dot(a,a),dot(b,b));
        if (!(area2 > (1e-14 * edge2) * edge2)) return 0;
    }
    if (area2 > 1e-20 && isfinite(area2)) return plane * rsqrt(area2);
    float u = rayEdgeExtent(a), v = rayEdgeExtent(b);
    if (!(u > 0 && v > 0 && isfinite(u) && isfinite(v))) return 0;
    plane = cross(a/u,b/v);
    float extent = rayEdgeExtent(plane);
    if (!(extent > 0) || !all(isfinite(plane))) return 0;
    return normalize(plane/extent);
}

// Dual vectors convert a world-space ray footprint to barycentric
// derivatives. Preserve the ordinary path exactly. When area squared
// leaves its usable range, normalize each edge independently and undo
// its scale after solving the dual basis.
void rayPlaneGradients(float3 a,float3 b,out float3 gu,out float3 gv) {
    float3 plane=cross(a,b);
    float area2=dot(plane,plane);
    if (area2>=1e-30 && isfinite(area2)) {
        float3 inverse=plane/area2;
        gu=cross(b,inverse);
        gv=cross(inverse,a);
        return;
    }
    gu=gv=0;
    float u=rayEdgeExtent(a),v=rayEdgeExtent(b);
    if (!(u>0 && v>0 && isfinite(u) && isfinite(v))) return;
    a/=u;
    b/=v;
    plane=cross(a,b);
    float extent=rayEdgeExtent(plane);
    if (!(extent>0) || !all(isfinite(plane))) return;
    plane/=extent;
    float3 inverse=plane/dot(plane,plane);
    gu=(cross(b,inverse)/extent)/u;
    gv=(cross(inverse,a)/extent)/v;
}

// Each split consumes the next low bit. Depth-first traversal visits at
// most one path per pattern, including the initial all-zero path.
static const uint paneSplitDepth = 2;
static const uint paneRouteCount = 1u << paneSplitDepth;
