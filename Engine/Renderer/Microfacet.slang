#pragma once
#include "Sampling.slang"

// RG = directional single-scatter loss and Schlick bias, BA = their
// cosine-weighted hemispherical means. Texel centers include both endpoints.
// Squared coordinates resolve the grazing region of low-roughness materials.
float4 ggxResponse(float mu, float rough) {
    float2 uv = float2(sqrt(saturate(mu)),saturate(rough));
    return response.SampleLevel((uv*127+0.5)/float2(128,256),0);
}

float3 singleAlbedo(float3 f0, float2 table, float edgeLoss=0) {
    return f0 * (1-table.x) + (1-edgeLoss-f0) * table.y;
}

// Kulla-Conty multiple scattering with the Fresnel geometric series.
// The Schlick fifth power has cosine-weighted mean 1/21.
float3 multipleFresnel(float3 f0, float meanLoss, float edgeLoss=0) {
    float3 f = f0 + (1-edgeLoss-f0) * (1.0/21.0);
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

// A dyed dielectric removes energy from every diffuse channel by
// its strongest reflection. Metal has no substrate contribution.
float3 substrate(SurfaceBRDF s,float3 ms,float2 table,float meanLoss) {
    if (s.dielectric.y>0) {
        float3 peak=s.dielectric.x;
        float loss=2-s.dielectric.y;
        float3 high=multipleFresnel(peak,meanLoss,loss);
        return saturate(1-singleAlbedo(peak,table,loss)-high*table.x);
    }
    return baseTransmission(s.f0,ms,table);
}

float3 broadAlbedo(SurfaceBRDF s,float4 table) {
    float3 ms=multipleFresnel(s.f0,table.z,s.edgeLoss);
    return s.diffuse*substrate(s,ms,table.xy,table.z)+ms*table.x;
}

// Fourier response of the fitted CIE matching curves from Belcour
// and Barla (2017), using optical path differences in micrometers.
// The two X lobes share the same interface sign. Converting after
// summation avoids an RGB wavelength approximation at high orders.
float3 coherenceXYZ(float gap) {
    float4 frequency=float4(10.5620345,11.2802026,13.8757864,14.0737068);
    float4 inverseWidth=float4(.17085470,.36733088,.26103525,.17876617);
    float4 strength=float4(.84659000,1.00022189,1.00112249,.15386831);
    float4 projected=strength*exp(-inverseWidth*(gap*gap))*cos(gap*frequency);
    return projected.xyz+float3(projected.w,0,0);
}

float3 spectrumRGB(float3 xyz) {
    return float3(dot(xyz,float3(3.2404542,-1.5371385,-.4985314)),
                  dot(xyz,float3(-.9692660,1.8760108,.0415560)),
                  dot(xyz,float3(.0556434,-.2040259,1.0572252)));
}

// Sum the incoherent series and the first two surviving interference
// orders. An internal reflection reverses phase when the lower index
// is on the incident side. Even orders have no phase reversal.
[noinline]
float3 thinFilmFresnel(float3 base,float2 film,float cosine) {
    float eta=film.x;
    float mu=sqrt(saturate(1-(1-cosine*cosine)/(eta*eta)));
    float a=(eta-1)/(eta+1);
    float r=lerp(a*a,1,pow(1-cosine,5.0));
    float3 amplitude=sqrt(saturate(base));
    float3 upper=1+amplitude,lower=eta*(1-amplitude);
    float3 ratio=(upper-lower)/(upper+lower);
    float3 reflected=lerp(ratio*ratio,1,pow(1-mu,5.0));
    float3 loopEnergy=min(r*reflected,.999999);
    float3 bounce=(1-r)*(1-r)*reflected/(1-loopEnergy);
    float3 steady=r+bounce;
    float gap=.002*eta*mu*film.y;
    if (gap>26) return saturate(steady);
    float3 signPhase=select(upper<lower,float3(1),float3(-1));
    float3 first=spectrumRGB(coherenceXYZ(gap)*signPhase);
    float3 second=spectrumRGB(coherenceXYZ(2*gap));
    return saturate(steady+2*(bounce-(1-r))*(sqrt(loopEnergy)*first+loopEnergy*second));
}

[noinline]
float3 coatedReflectance(float3 base,float grazing,float3 film,float vh) {
    float3 plain=lerp(base,float3(grazing),pow(1-vh,5.0));
    return lerp(plain,thinFilmFresnel(base,film.xy,vh),film.z);
}

// A split-sum lookup needs an equivalent normal-incidence coefficient
// at the current view. Direct and sampled light still use V.H exactly.
float3 equivalentF0(float3 reflection,float grazing,float mu) {
    float t=pow(1-mu,5.0);
    return saturate((reflection-grazing*t)/max(1-t,1e-6));
}

[noinline]
void applyIridescence(inout SurfaceBRDF s,float3 base,float metal,float3 dielectric,float strength) {
    s.filmBase=base;
    s.filmDielectric=float4(dielectric,strength);
    s.clear.iridescence.w=metal;
    float3 layer=s.clear.iridescence.xyz;
    float edge=lerp(strength,1,layer.z);
    float3 f=coatedReflectance(dielectric,strength,layer,s.nv);
    float3 peak=equivalentF0(f,edge,s.nv);
    s.dielectric=float2(max(peak.r,max(peak.g,peak.b)),1+edge);
    s.f0=peak;
    s.edgeLoss=(1-edge)*(1-metal);
    if (metal>0) {
        float3 conductor=coatedReflectance(base,1,layer,s.nv);
        s.f0=lerp(peak,equivalentF0(conductor,1,s.nv),metal);
    }
}

[noinline]
float3 interferenceResponse(SurfaceBRDF s,float vh) {
    float4 film=s.clear.iridescence;
    float3 dielectric=0;
    if (film.w<1) dielectric=coatedReflectance(s.filmDielectric.rgb,s.filmDielectric.a,film.xyz,vh);
    if (film.w>0) return lerp(dielectric,coatedReflectance(s.filmBase,1,film.xyz,vh),film.w);
    return dielectric;
}

float3 surfaceFresnel(SurfaceBRDF s,float vh) {
    if ((materialLayoutFeatures&(16u<<23))!=0 && s.clear.iridescence.z>0)
        return interferenceResponse(s,vh);
    return s.f0+(1-s.edgeLoss-s.f0)*pow(1-vh,5.0);
}

// Return pi * f for the broad terms. Entry and exit are symmetric. Each
// residual is normalized by its own hemispherical mean, so integrating
// over incident directions gives precisely broadAlbedo at the view.
float3 broadResponse(SurfaceBRDF s, float nl) {
    float rough = sqrt(sqrt(s.alphaSquared));
    float4 v = ggxResponse(s.nv,rough);
    float2 l = ggxResponse(nl,rough).xy;
    float3 ms = multipleFresnel(s.f0,v.z,s.edgeLoss);
    float3 tV = substrate(s,ms,v.xy,v.z);
    float3 tL = substrate(s,ms,l,v.z);
    float3 mean = substrate(s,ms,v.zw,v.z);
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

bool anisotropic(SurfaceBRDF s) {
    return (materialLayoutFeatures&(8u<<23))!=0 && s.clear.anisotropy.w>0;
}

// Directional slope variance and correlated visibility share the
// tangent-frame roughness pair. The perpendicular alpha is unchanged.
float2 slopeWidths(SurfaceBRDF s) {
    float a=sqrt(s.alphaSquared);
    float stretch=s.clear.anisotropy.w;
    return float2(lerp(a,1,stretch*stretch),a);
}
float projectedWidth(SurfaceBRDF s,float3 direction,float mu) {
    float total=mu*mu*(1-s.alphaSquared)+s.alphaSquared;
    if (anisotropic(s)) {
        float t=dot(direction,s.clear.anisotropy.xyz);
        float at=slopeWidths(s).x;
        total+=(at*at-s.alphaSquared)*t*t;
    }
    return sqrt(max(0,total));
}

// An elliptic GGX lobe convolved with the projected footprint of a
// finite emitter. Include the foreshortening along the view projection.
float ellipticalDensity(SurfaceBRDF s,float3 h,float nh,float vh,float cap) {
    float3 t=s.clear.anisotropy.xyz,b=cross(s.n,t);
    float2 width=slopeWidths(s);
    float2 hxy=float2(dot(t,h),dot(b,h));
    if (cap>0) {
        float2 projection=float2(dot(t,s.v),dot(b,s.v));
        float2 variance=(.5*cap)*(1+projection*projection/max(vh*vh,.0025));
        width=sqrt(width*width+variance);
    }
    float2 q=hxy/width;
    float radius=dot(q,q)+nh*nh;
    return rcp(max(1e-20,pi*width.x*width.y*radius*radius));
}

// Single-scatter Schlick GGX with height-correlated Smith masking.
// Use the cross product at the specular peak to avoid cancellation in
// 1 - (N.H)^2 when evaluating smooth surfaces.
float3 projectedGGX(SurfaceBRDF s, float3 l, float cap) {
    float nl = saturate(dot(s.n,l));
    if (nl <= 0) return 0;
    float3 h = (s.v + l) * rsqrt(max(dot(s.v+l,s.v+l),1e-10));
    float nh = saturate(dot(s.n,h));
    float vh = saturate(dot(s.v,h));
    float a2 = s.alphaSquared;
    float d = anisotropic(s) ? ellipticalDensity(s,h,nh,vh,cap) : ggxDensity(s.n,s.v,l,h,nh,vh,a2,cap);
    float lambdaV = nl * projectedWidth(s,s.v,s.nv);
    float lambdaL = s.nv * projectedWidth(s,l,nl);
    float g = 0.5 / max(lambdaV + lambdaL, 1e-8);
    float3 f = surfaceFresnel(s,vh);
    return nl * f * (d*g);
}

// The minimal retroreflective microfacet model rotates V by pi around
// the shading normal. Its projected cosine and the integrated albedo
// stay unchanged. H, visibility and Fresnel use the rotated direction.
float retroWeight(SurfaceBRDF s) {
    return (additionalMaterialFeatures & 512u) != 0 ? s.clear.retroreflection : 0;
}

SurfaceBRDF retroView(SurfaceBRDF s) {
    s.v = reflect(-s.v,s.n);
    return s;
}

float3 evaluateSingle(SurfaceBRDF s, float3 l, float cap = 0) {
    float w = retroWeight(s);
    [branch] if (w <= 0) return projectedGGX(s,l,cap);
    float3 retro = projectedGGX(retroView(s),l,cap);
    if (w >= 1) return retro;
    return (1-w)*projectedGGX(s,l,cap) + w*retro;
}

float3 evaluateDry(SurfaceBRDF s, float3 l, float cap = 0) {
    float nl = saturate(dot(s.n,l));
    if (nl <= 0) return 0;
    return evaluateSingle(s,l,cap) + broadResponse(s,nl)*(nl/pi);
}

// Sample GGX normals visible from the incident direction (Heitz, 2018).
float3 sampleGGX(SurfaceBRDF s, float2 u) {
    float2 alpha = anisotropic(s) ? slopeWidths(s) : float2(sqrt(s.alphaSquared));
    float3 tangent = anisotropic(s) ? s.clear.anisotropy.xyz : tangentAxis(s.n);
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

// Select one lobe and restore a uniform VNDF sample conditional on
// that choice. Specialized estimators can use the selected view for
// their analytic GGX cancellation without consuming an extra sample.
SurfaceBRDF reflectionComponent(SurfaceBRDF s, inout float2 u) {
    float w = retroWeight(s);
    [branch] if (w <= 0) return s;
    if (w >= 1) return retroView(s);
    if (u.x < w) {
        u.x /= w;
        return retroView(s);
    }
    u.x = (u.x-w)/(1-w);
    return s;
}

float3 visibleReflection(SurfaceBRDF s, float2 u) {
    SurfaceBRDF selected = reflectionComponent(s,u);
    return sampleGGX(selected,u);
}

float visibleGGXDensity(SurfaceBRDF s, float3 l) {
    float3 h = normalize(s.v + l);
    float nh = saturate(dot(s.n, h));
    float a2 = s.alphaSquared;
    float3 sine = cross(h,s.n);
    float t = dot(sine,sine) + nh*nh*a2;
    float d = a2 / (pi * t * t);
    if (anisotropic(s)) d=ellipticalDensity(s,h,nh,saturate(dot(s.v,h)),0);
    return 0.5 * d / (s.nv + projectedWidth(s,s.v,s.nv));
}

// Both NEE and path continuation require the complete mixture PDF,
// regardless of which component generated the direction.
float reflectionDensity(SurfaceBRDF s, float3 l) {
    float w = retroWeight(s);
    [branch] if (w <= 0) return visibleGGXDensity(s,l);
    float retro = visibleGGXDensity(retroView(s),l);
    if (w >= 1) return retro;
    return (1-w)*visibleGGXDensity(s,l) + w*retro;
}
