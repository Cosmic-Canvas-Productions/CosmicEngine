#pragma once

// A finite, world-anchored layer. Below the base the medium is homogeneous.
// Above it the extinction coefficient falls exponentially with altitude.
float exponentialMean(float x) {
    return x < 0.002 ? 1 - x * (0.5 - x / 6) : (1 - exp(-x)) / x;
}

float thickness(float y0, float y1, float distance, float4 medium) {
    float a = min(y0, y1) - medium.y;
    float b = max(y0, y1) - medium.y;
    float positive = max(0, b) - max(0, a);
    float above = a >= 0 ? 1 : saturate(positive / max(b-a, 1e-8));
    float integral = exp(-medium.z * max(0, a)) * exponentialMean(medium.z * positive);
    return medium.x * distance * lerp(1, integral, above);
}

float2 volumeInterval(float3 p, float3 direction, float maximum, float3 center, float radius) {
    float3 o = center - p;
    float mid = dot(o, direction);
    float3 radial = cross(o, direction);
    float d = radius * radius - dot(radial, radial);
    if (d <= 0) return 0;
    float halfWidth = sqrt(d);
    return clamp(float2(mid - halfWidth, mid + halfWidth), 0, maximum);
}

float beamTransmittance(float3 p, float3 direction, float maximum, float3 center, float4 medium) {
    if (medium.x <= 0) return 1;
    float2 interval = volumeInterval(p, direction, maximum, center, medium.w);
    float2 y = p.y + interval * direction.y;
    return exp(-thickness(y.x, y.y, interval.y - interval.x, medium));
}

// Both vectors point away from the camera side of the light path. Positive
// g scatters forward, putting the peak around the observed light source.
float hgPhase(float cosine, float g) {
    // This form retains the narrow forward or backward peak for
    // |g| near one without subtracting nearly equal numbers.
    float a=min(abs(g),asfloat(0x3f7fffffu));
    float d=(1-a)*(1-a)+2*a*(1-clamp(g<0 ? -cosine : cosine,-1.0,1.0));
    return (1-a)*(1+a)*0.07957747154595*rsqrt(d)/d;
}

#ifdef COSMIC_RAY_QUERY
float3 samplePhase(float3 viewRay, float g, float2 uv) {
    // Invert the phase CDF in terms of u and its complement. Writing
    // 1+g*(1-2u) as a sum of nonnegative terms retains both poles near
    // |g|=1 and gives the exact isotropic limit without dividing by g.
    g=clamp(g,-asfloat(0x3f7fffffu),asfloat(0x3f7fffffu));
    float u=uv.x,v=1-u;
    float left=(1-g)*u,right=(1+g)*v;
    float inv=rcp(left+right);
    float lo=(1-g)*inv, hi=(1+g)*inv;
    float oneMinus=2*lo*lo*u*(u+right);
    float onePlus=2*hi*hi*v*(v+left);
    float cosine=oneMinus<onePlus ? 1-oneMinus : onePlus-1;
    float sine=sqrt(max(0,oneMinus*onePlus));
    float3 tangent = tangentAxis(viewRay);
    float a = 6.283185307 * uv.y;
    return cosine * viewRay + sine * (cos(a) * tangent + sin(a) * cross(viewRay, tangent));
}
#endif
