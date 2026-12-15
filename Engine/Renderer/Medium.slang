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
    float d = max(1e-5, 1 + g*g - 2*g*clamp(cosine, -1.0, 1.0));
    return (1 - g*g) * 0.07957747154595 * rsqrt(d) / d;
}

#ifdef COSMIC_RAY_QUERY
float3 samplePhase(float3 viewRay, float g, float2 uv) {
    float x = 1 - 2*uv.x;
    float scale = (1 - g*g) / (1 + g*x);
    float cosine = abs(g) < 0.001 ? x : (1 + g*g - scale*scale) / (2*g);
    cosine = clamp(cosine, -1, 1);
    float sine = sqrt(max(0, 1 - cosine*cosine));
    float3 tangent = tangentAxis(viewRay);
    float a = 6.283185307 * uv.y;
    return cosine * viewRay + sine * (cos(a) * tangent + sin(a) * cross(viewRay, tangent));
}
#endif
