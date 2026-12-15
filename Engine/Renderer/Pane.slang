#pragma once

// Incoherent parallel slab in air. Its internal round trips are summed
// before sampling or compositing, including Beer attenuation on each leg.
// The return value contains reflected and transmitted energy, in order.
float2 slabResponse(float cosine, float eta, float opticalDepth) {
    float a = saturate(abs(cosine));
    float b = sqrt(max(1 - (1-a*a)/(eta*eta),0));
    if (eta <= 1) return float2(0,exp(-opticalDepth/max(a,1e-8)));
    float s = (a-eta*b)/(a+eta*b);
    float p = (b-eta*a)/(b+eta*a);
    float f = saturate(0.5*(s*s+p*p));
    if (f >= 1) return float2(1,0);
    float path = exp(-opticalDepth/b);
    float k = f*path;
    float t = (1-f)*(1-f)*path/((1-k)*(1+k));
    return float2(f+k*t,t);
}

float2 paneResponse(float4 material, float cosine) {
    return slabResponse(cosine,-material.z,-material.w);
}

// The common transparent pipeline takes straight alpha. Its final RGB is
// R times radiance on the reflected ray plus T times the visible receiver.
float4 paneBlend(float2 rt, float3 reflected) {
    float opacity = saturate(1-rt.y);
    return float4(reflected*(rt.x/max(opacity,1e-8)),opacity);
}
