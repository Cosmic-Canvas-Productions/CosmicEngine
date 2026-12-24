#pragma once

// Evaluate the same packed FBX layers at an arbitrary ray hit. Both camera
// and off-screen hits address the original draw packet and instance slot.
struct RayMaterial {
    float3 face, n;
    float3 albedo;
    float rough, metal;
    uint kind;
    float layer; // water coverage or sheet transmission
};

float2 uvFootprint(float3 offset, float3 gu, float3 gv, float2 uv1, float2 uv2) {
    return dot(offset, gu) * uv1 + dot(offset, gv) * uv2;
}

// Capture and shadow replay both offset the ray from this exact side.
// Quantizing the geometric normal first would move silhouette rays.
float3 captureFront(InstanceData instance, float3 face, float3 normals) {
    float3 front = mul(instance.normal,float4(normals,0)).xyz;
    return dot(front,face) < 0 ? -face : face;
}

float2 capturePlane(float3 p, uint axis) {
    return axis == 0 ? p.yz : axis == 1 ? p.zx : p.xy;
}

RayMaterial resolveRayMaterial(RayContact hit, float3 direction, float diameter, out float3 position,
                               out float alpha, bool captureBack = false, uint chartAxis = 3, bool posed = false) {
    alpha = 1;
    uint4 packet = drawPackets[hit.packet];
    InstanceData instance = instances[packet.y];
    uint first = packet.x + 3u * hit.triangle;
    MeshVertex a = loadVertex(indexStream[first]);
    MeshVertex b = loadVertex(indexStream[first + 1]);
    MeshVertex c = loadVertex(indexStream[first + 2]);
    float3 w = float3(1 - hit.barycentric.x - hit.barycentric.y, hit.barycentric);
    float3 e1 = mul(instance.world, float4(b.position - a.position, 0)).xyz;
    float3 e2 = mul(instance.world, float4(c.position - a.position, 0)).xyz;
    float3 plane = cross(e1, e2);
    // A skinned triangle can close to a line or a point while its bind
    // chart is still populated. Do not normalize its plane or sample the
    // resulting gradients. A zero face signals an empty chart texel.
    if (posed) {
        float edge2 = max(dot(e1,e1),dot(e2,e2));
        float area2 = dot(plane,plane);
        if (!isfinite(area2) || !(area2 > (1e-14 * edge2) * edge2)) {
            position = 0;
            return (RayMaterial)0;
        }
    }
    float3 face = normalize(plane);
    position = mul(instance.world, float4(a.position * w.x + b.position * w.y + c.position * w.z, 1)).xyz;
    // Emission is one-sided and follows the original triangle winding.
    // Preserve that side even when transport arrives from the interior.
    if (materials[packet.z].y == 5) {
        RayMaterial light = (RayMaterial)0;
        light.face = face;
        light.kind = 5;
        return light;
    }
    if (chartAxis < 3) {
        // At capture time the original mesh normals select the outward side.
        face = captureFront(instance,face,a.normal + b.normal + c.normal);
        if (captureBack) face = -face;
        direction = -face;
    } else if (dot(face, direction) > 0) face = -face;

    float2 uv1 = b.uv - a.uv, uv2 = c.uv - a.uv;
    float3 dx, dy;
    float2 tx, ty;
    if (chartAxis < 3) {
        // Atlas cells have a fixed footprint in the projected bind
        // triangle. Carry the same barycentric derivatives into the live
        // triangle for the tangent frame and into UV space for the mips.
        float3 v0 = a.position, v1 = b.position, v2 = c.position;
        if (posed) {
            v0 = vertexPosition(bindIndex(indexStream[first]));
            v1 = vertexPosition(bindIndex(indexStream[first+1]));
            v2 = vertexPosition(bindIndex(indexStream[first+2]));
        }
        float2 u = capturePlane(v1-v0,chartAxis), v = capturePlane(v2-v0,chartAxis);
        float det = u.x*v.y-u.y*v.x;
        float scale = abs(det) > 1e-30 ? diameter/det : 0;
        dx = (e1*v.y - e2*u.y)*scale;
        dy = (e2*u.x - e1*v.x)*scale;
        tx = (uv1*v.y - uv2*u.y)*scale;
        ty = (uv2*u.x - uv1*v.x)*scale;
    } else {
        // Project the ray cone onto the triangle plane. These anisotropic
        // differentials drive the same texture filtering as the raster path.
        float3 t = tangentAxis(direction), s = cross(direction, t);
        float3 project = direction / max(0.0001, -dot(face, direction));
        dx = (t + dot(face, t) * project) * diameter;
        dy = (s + dot(face, s) * project) * diameter;
        float3 reciprocal = plane / max(dot(plane, plane), 1e-30);
        float3 gu = cross(e2, reciprocal), gv = cross(reciprocal, e1);
        tx = uvFootprint(dx, gu, gv, uv1, uv2);
        ty = uvFootprint(dy, gu, gv, uv1, uv2);
    }
    float4 material = materials[packet.z];
    float3 uv = float3(a.uv * w.x + b.uv * w.y + c.uv * w.z, material.x);
    float4 color = materialColor(uv, tx, ty);
    float3 base = color.rgb;
    alpha = color.a;
    float4 maps = materialSurface(uv, tx, ty);
    float3 n = normalize(mul(instance.normal, float4(a.normal, 0)).xyz) * w.x +
               normalize(mul(instance.normal, float4(b.normal, 0)).xyz) * w.y +
               normalize(mul(instance.normal, float4(c.normal, 0)).xyz) * w.z;
    n = normalize(n);
    if (dot(n, direction) > 0) n = -n;
    if (material.y != 1) n = mappedNormal(n, dx, dy, tx, ty, maps.xy);
    n = validShadingNormal(n,face,-direction);
    RayMaterial result = {face, n, base, clamp(maps.z, 0.08, 1), metalContent(material.y,maps.w), uint(material.y),
                          layerWeight(material,position,face,maps.w)};
    if (result.kind == 1) {
        result.rough = 0.12;
        result.metal = 0;
        result.albedo = 0;
    }
    return result;
}

RayMaterial rayMaterial(RayContact hit, float3 direction, float diameter) {
    float3 position;
    float alpha;
    return resolveRayMaterial(hit,direction,diameter,position,alpha);
}

SurfaceBRDF rayBRDF(RayMaterial m, float3 v) {
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.n = m.n;
    s.v = v;
    s.nv = max(saturate(dot(m.n, v)), 0.0001);
    s.f0 = lerp(float3(0.04), m.albedo, m.metal);
    s.diffuse = m.albedo * (1 - m.metal);
    s.alphaSquared = m.rough * m.rough * m.rough * m.rough;
    configureLayers(s,m.face,float(m.kind),m.metal,m.layer);
    return s;
}
