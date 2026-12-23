#pragma once
#include "Sampling.slang"

// RG = directional single-scatter loss and Schlick bias, BA = their
// cosine-weighted hemispherical means. Texel centers include both endpoints.
// Squared coordinates resolve the grazing region of low-roughness materials.
float4 ggxResponse(float mu, float rough) {
    float2 uv = float2(sqrt(saturate(mu)),saturate(rough));
    return response.SampleLevel((uv*127+0.5)/float2(128,256),0);
}

float3 singleAlbedo(float3 f0, float2 table) {
    return f0 * (1-table.x) + (1-f0) * table.y;
}

// Kulla-Conty multiple scattering with the Fresnel geometric series.
// The Schlick fifth power has cosine-weighted mean 1/21.
float3 multipleFresnel(float3 f0, float meanLoss) {
    float3 f = f0 + (1-f0) * (1.0/21.0);
    return f*f*(1-meanLoss) / max(1-f*meanLoss,1e-6);
}

float3 baseTransmission(float3 f0, float3 ms, float2 table) {
    return saturate(1-singleAlbedo(f0,table)-ms*table.x);
}

// The returned energy is the whole broad lobe. It includes the substrate
// and the multiple reflections between microfacets. Only the single
// reflection uses the sharp specular estimator in real-time transport.
float3 broadAlbedo(float3 f0, float3 rho, float4 table) {
    float3 ms = multipleFresnel(f0,table.z);
    return rho * baseTransmission(f0,ms,table.xy) + ms * table.x;
}

// Return pi * f for the broad terms. Entry and exit are symmetric. Each
// residual is normalized by its own hemispherical mean, so integrating
// over incident directions gives precisely broadAlbedo at the view.
float3 broadResponse(SurfaceBRDF s, float nl) {
    float rough = sqrt(sqrt(s.alphaSquared));
    float4 v = ggxResponse(s.nv,rough);
    float2 l = ggxResponse(nl,rough).xy;
    float3 ms = multipleFresnel(s.f0,v.z);
    float3 tV = baseTransmission(s.f0,ms,v.xy);
    float3 tL = baseTransmission(s.f0,ms,l);
    float3 mean = baseTransmission(s.f0,ms,v.zw);
    return s.diffuse*tV*tL / max(mean,1e-6) + ms * (v.x*l.x/max(v.z,1e-7));
}

// The directional limit is used for individual path samples. Direct
// sunlight and spherical lamps average GGX over the source disk. The
// slope footprint of a circular light stretches across the incidence
// plane at grazing angles. Rescale its axes to a circle of equal area
// after including the microsurface width on both axes.
float ggxDensity(float3 n, float3 v, float3 l, float3 h, float nh, float vh, float a2, float cap) {
    float3 sine = cross(n,h);
    float s2 = dot(sine,sine);
    float c2 = nh*nh;
    float t = s2+c2*a2;
    float radius2 = .5*cap;
    float projection = max(vh*vh,.0025);
    [branch] if (radius2 <= .002*a2*projection) return a2/(pi*t*t);

    float wide = radius2/projection;
    float area = sqrt((a2+radius2)*(a2+wide));
    float q = area-a2;
    float3 offset = .5*(l-reflect(-v,n));
    float distance2 = (a2*s2+wide*dot(offset,offset))/area;
    // Integral of a^2 / (pi (a^2 + r^2)^2) over a disk in slope
    // space, with the cosine factors folded in. Rationalize outside
    // the disk so the far tail retains precision as its radius shrinks.
    float b = distance2+c2*(a2-q);
    float root = sqrt(b*b+4*a2*q*c2*c2);
    float average = b >= 0 ? 2*a2/(pi*root*(root+b)) : .5*(root-b)/(pi*q*c2*c2*root);
    // Input illuminance uses the projected disk, pi*sin(theta)^2.
    // A mirror measures radiance per solid angle, 2*pi*cap. Restore
    // their ratio as the source footprint dominates the GGX width.
    return average * (1 + (q/area)*radius2/(1-radius2));
}

// Single-scatter Schlick GGX with height-correlated Smith masking.
// Use the cross product at the specular peak to avoid cancellation in
// 1 - (N.H)^2 when evaluating smooth surfaces.
float3 evaluateSingle(SurfaceBRDF s, float3 l, float cap = 0) {
    float nl = saturate(dot(s.n,l));
    if (nl <= 0) return 0;
    float3 h = (s.v + l) * rsqrt(max(dot(s.v+l,s.v+l),1e-10));
    float nh = saturate(dot(s.n,h));
    float vh = saturate(dot(s.v,h));
    float a2 = s.alphaSquared;
    float d = ggxDensity(s.n,s.v,l,h,nh,vh,a2,cap);
    float lambdaV = nl * sqrt(s.nv*s.nv*(1-a2) + a2);
    float lambdaL = s.nv * sqrt(nl*nl*(1-a2) + a2);
    float g = 0.5 / max(lambdaV + lambdaL, 1e-8);
    float3 f = s.f0 + (1-s.f0) * pow(1-vh, 5.0);
    return nl * f * (d*g);
}

float3 evaluateDry(SurfaceBRDF s, float3 l, float cap = 0) {
    float nl = saturate(dot(s.n,l));
    if (nl <= 0) return 0;
    return evaluateSingle(s,l,cap) + broadResponse(s,nl)*(nl/pi);
}

// Sample GGX normals visible from the incident direction (Heitz, 2018).
float3 visibleReflection(SurfaceBRDF s, float2 u) {
    float alpha = sqrt(s.alphaSquared);
    float3 tangent = tangentAxis(s.n);
    float3 view = float3(dot(s.v, tangent), dot(s.v, cross(s.n, tangent)), s.nv);
    float3 vh = normalize(float3(alpha * view.xy, view.z));
    float l2 = dot(vh.xy, vh.xy);
    float3 t1 = l2 > 0 ? float3(-vh.y, vh.x, 0) * rsqrt(l2) : float3(1,0,0);
    float3 t2 = cross(vh, t1);
    float2 disk = sampleDisk(u);
    disk.y = lerp(sqrt(max(0, 1 - disk.x * disk.x)), disk.y, 0.5 + 0.5 * vh.z);
    float3 nh = t1 * disk.x + t2 * disk.y + vh * sqrt(max(0, 1 - dot(disk, disk)));
    float3 h = normalize(float3(alpha * nh.xy, max(0, nh.z)));
    return reflect(-s.v, localToWorld(s.n, tangent, h));
}

float reflectionDensity(SurfaceBRDF s, float3 l) {
    float3 h = normalize(s.v + l);
    float nh = saturate(dot(s.n, h));
    float a2 = s.alphaSquared;
    float3 sine = cross(h,s.n);
    float t = dot(sine,sine) + nh*nh*a2;
    float d = a2 / (pi * t * t);
    return 0.5 * d / (s.nv + sqrt(s.nv * s.nv * (1 - a2) + a2));
}
