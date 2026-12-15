#pragma once

// Symmetric finite Kubelka-Munk layer below the rough wax interface.
// The texture carries the reflectance of an optically deep layer and
// q = 1/(1+S*d), where S*d is the dimensionless scattering thickness.
// Work in linear RGB. A bounded exponential avoids sinh/cosh overflow on
// very dark pigment or thick veins, including strongly filtered texels.
struct LeafFlux {
    float3 reflected;
    float3 transmitted;
};

LeafFlux leafFlux(float3 pigment, float q) {
    float3 r = saturate(pigment);
    if (q <= 0) return {r, float3(0)};
    if (q >= 1) return {float3(0), float3(1)};
    float h = (1-q)/q;
    float3 b = (1-r*r) / max(2*r,1e-8);
    float3 z = exp(-b*h);
    float3 inv = rcp(max(1-r*r*z*z,1e-8));
    // At vanishing absorption, R = h/(1+h) and T = 1/(1+h).
    float3 front = select(r >= 0.9999,float3(1-q),r*(1-z*z)*inv);
    float3 back = select(r >= 0.9999,float3(q),z*(1-r*r)*inv);
    return {front, back};
}
