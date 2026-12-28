#pragma once
#include "Leaf.slang"

// Thin, dyed fiber layers. The weave is a mixture of a Charlie fiber
// interface and the existing conductor/dielectric GGX interface. The
// surviving light reaches a diffusely reflecting and transmitting sheet.
[vk::constant_id(2702)]
const uint skipSheets = 0;

bool isLeaf(float kind) { return skipSheets == 0 && kind == 6; }
bool sheetKind(float kind) { return skipSheets == 0 && (kind == 4 || kind == 6 || kind == 9); }
// A leaf has a waxy dielectric interface without a fiber component.
// Zero thickness control recovers an opaque GGX dielectric.
float metalContent(float kind, float channel) { return isLeaf(kind) ? 0 : channel; }
bool hasSheen(float4 sheen) {
    return (materialLayoutFeatures&(4u<<23))!=0 && any(sheen.rgb>0);
}
bool hasSheen(SurfaceLayer layer) { return hasSheen(layer.sheen); }
bool opticalSheet(SurfaceLayer layer) {
    return hasSheen(layer) || ((materialLayoutFeatures&(32u<<23))!=0 && layer.diffuseTransmission.a>0);
}
float backWeight(SurfaceBRDF s) {
    return opticalSheet(s.clear) ? s.clear.diffuseTransmission.a : s.weave.y;
}
bool thinSheet(SurfaceBRDF s) { return opticalSheet(s.clear) || (skipSheets == 0 && any(s.weave > 0)); }

float layerWeight(float4 material, float3 p, float3 face, float channel) {
    if (isLeaf(material.y)) return saturate(material.z * channel);
    if (material.y == 3 || material.y == 7 || material.y == 8) return 0; // z selects an overlay mode.
    if (sheetKind(material.y)) return saturate(material.z);
    return filmCoverage(material.z,p,face);
}

void configureLayers(inout SurfaceBRDF s, float3 face, float kind, float metal, float weight) {
    bool sheet = kind!=9 && sheetKind(kind);
    // Metallic thread progressively replaces the dielectric weave.
    s.weave = isLeaf(kind) ? float2(0,weight) : sheet ? float2(0.84,weight)*(1-metal) : float2(0);
    applyFilm(s,face,sheet ? 0 : weight);
}

// A = projected fiber area. C = directional single-scatter sheen albedo.
// Both and their projected means are integrated in Sheen.hpp.
float4 fiberTable(float mu, float rough) {
    float2 uv = float2(sqrt(saturate(mu)),saturate(rough));
    return response.SampleLevel((uv*127+float2(0.5,128.5))/float2(128,256),0);
}

float3 sheenColor(SurfaceBRDF s) {
    return s.weave.x * (0.12 + 0.42*sqrt(saturate(s.diffuse)));
}

float3 fiberTransmission(SurfaceBRDF s, float3 multiple, float2 ggx, float sheen) {
    float3 reflected = singleAlbedo(s.f0,ggx,s.edgeLoss) + multiple*ggx.x;
    return saturate(1 - (1-s.weave.x)*reflected - sheenColor(s)*sheen);
}

// A shorter average path through the dye gives colored light on the
// unilluminated side. The two base coefficients always sum to at most one.
float3 sheetPigment(SurfaceBRDF s, bool reverse) {
    if (s.weave.x == 0) {
        LeafFlux flux = leafFlux(s.diffuse, s.weave.y);
        return reverse ? flux.transmitted : flux.reflected;
    }
    return reverse ? s.weave.y * sqrt(saturate(s.diffuse)) : (1-s.weave.y) * s.diffuse;
}

struct SheetAlbedo {
    float3 single;
    float3 front;
    float3 back;
};

float sheenSlope(SurfaceBRDF s) {
    return max(1.0/127.0,s.clear.sheen.w*s.clear.sheen.w);
}

float sheenEnergy(SurfaceBRDF s,float mu) {
    return fiberTable(mu,sheenSlope(s)).y;
}

float lowerWeight(SurfaceBRDF s,float energy) {
    return 1-colorPeak(s.clear.sheen.rgb)*saturate(energy);
}

// Camera rays and direct light connections cross the same interfaces.
// The clearcoat is separate because its normal may differ.
[noinline]
float3 transmittedFraction(float mu,float3 f0,float4 reflectance,float3 film,float4 sheen,
                           float3 base,float4 throughTint) {
    float c=1-mu;
    // Wavefront 6 uses (1 - Ks) directly. Wavefront 7, FBX and glTF
    // apply angle-dependent Fresnel loss at this interface.
    float edge=throughTint.w==2 ? 0 : c*c*c*c*c;
    float3 pass=all(f0==0) ? float3(1) : (1-f0)*(1-edge);
    if (reflectance.a<0)
        pass=1-lerp(colorPeak(reflectance.rgb),specularWeight(reflectance.a),edge);
    if ((materialLayoutFeatures&(16u<<23))!=0 && film.z>0) {
        float3 bottom=reflectance.a<0 ? reflectance.rgb : f0;
        float grazing=reflectance.a<0 ? specularWeight(reflectance.a) : 1;
        pass=1-colorPeak(coatedReflectance(bottom,grazing,film,mu));
    }
    if (hasSheen(sheen))
        pass*=1-colorPeak(sheen.rgb)*fiberTable(mu,max(1.0/127.0,sheen.a*sheen.a)).y;
    return pass*transportFraction(throughTint.w>0 ? throughTint.rgb : base);
}

// KHR_materials_sheen is a layer over the whole GGX material. The
// artist's reflection and transmission dyes are independent. In
// particular, no front albedo multiplies the light from behind.
[noinline]
SheetAlbedo physicalAlbedo(SurfaceBRDF s,float rough,bool average) {
    float4 ggx=ggxResponse(s.nv,rough);
    float4 fiber=fiberTable(s.nv,sheenSlope(s));
    if (average) ggx.xy=ggx.zw;
    float3 ms=multipleFresnel(s.f0,ggx.z,s.edgeLoss);
    float3 transmitted=substrate(s,ms,ggx.xy,ggx.z);
    float e=average ? fiber.w : fiber.y;
    float under=lowerWeight(s,e);
    SheetAlbedo a;
    a.front=(s.diffuse*transmitted+ms*ggx.x)*under+s.clear.sheen.rgb*e;
    a.back=s.clear.diffuseTransmission.rgb*s.clear.diffuseTransmission.a*transmitted*under;
    a.single=singleAlbedo(s.f0,ggx.xy,s.edgeLoss)*under;
    return a;
}

float sheenUnderlying(SurfaceBRDF s,float nl) {
    if (!hasSheen(s.clear)) return 1;
    return lowerWeight(s,max(sheenEnergy(s,s.nv),sheenEnergy(s,abs(nl))));
}

[noinline]
float3 physicalBroad(SurfaceBRDF s,float3 l) {
    float nl=dot(s.n,l);
    float under=sheenUnderlying(s,nl);
    if (nl<=0) {
        if (s.clear.diffuseTransmission.a<=0) return 0;
        float rough=sqrt(sqrt(s.alphaSquared));
        float4 v=ggxResponse(s.nv,rough);
        float2 a=ggxResponse(-nl,rough).xy;
        float3 ms=multipleFresnel(s.f0,v.z,s.edgeLoss);
        float3 energy=substrate(s,ms,v.xy,v.z)*substrate(s,ms,a,v.z)/max(substrate(s,ms,v.zw,v.z),1e-6);
        return (under*s.clear.diffuseTransmission.a)*s.clear.diffuseTransmission.rgb*energy;
    }
    float3 front=under*broadResponse(s,nl);
    if (!hasSheen(s.clear)) return front;
    float slope=sheenSlope(s);
    float3 h=normalize(s.v+l);
    float nh=saturate(dot(s.n,h));
    float exponent=1/slope;
    float charlie=(2+exponent)*pow(max(0,1-nh*nh),.5*exponent);
    float smith=nl*fiberTable(s.nv,slope).x+s.nv*fiberTable(nl,slope).x-s.nv*nl;
    return front+s.clear.sheen.rgb*(charlie/max(8*smith,1e-7));
}

SheetAlbedo sheetAlbedo(SurfaceBRDF s, float rough, bool average) {
    if (opticalSheet(s.clear)) return physicalAlbedo(s,rough,average);
    float4 ggx = ggxResponse(s.nv,rough);
    float4 fiber = fiberTable(s.nv,rough);
    if (average) {
        ggx.xy = ggx.zw;
        fiber.xy = fiber.zw;
    }
    float3 ms = multipleFresnel(s.f0,ggx.z,s.edgeLoss);
    float3 t = fiberTransmission(s,ms,ggx.xy,fiber.y);
    SheetAlbedo result;
    result.single = singleAlbedo(s.f0,ggx.xy,s.edgeLoss)*(1-s.weave.x);
    result.front = ms*(ggx.x*(1-s.weave.x)) + sheenColor(s)*fiber.y + sheetPigment(s,false)*t;
    result.back = sheetPigment(s,true)*t;
    return result;
}

// Return pi * f for the unpolarized broad lobes. Division by projected
// area includes the correlated Smith masking term, even close to grazing.
float3 sheetBroad(SurfaceBRDF s, float3 l) {
    if (opticalSheet(s.clear)) return physicalBroad(s,l);
    float rough = clamp(sqrt(sqrt(s.alphaSquared)),0.08,1.0);
    float c = dot(s.n,l);
    float nl = saturate(abs(c));
    float4 v = ggxResponse(s.nv,rough);
    float2 a = ggxResponse(nl,rough).xy;
    float4 fv = fiberTable(s.nv,rough);
    float2 fl = fiberTable(nl,rough).xy;
    float3 ms = multipleFresnel(s.f0,v.z,s.edgeLoss);
    float3 tv = fiberTransmission(s,ms,v.xy,fv.y);
    float3 tl = fiberTransmission(s,ms,a,fl.y);
    float3 mean = fiberTransmission(s,ms,v.zw,fv.w);
    float3 base = sheetPigment(s,c < 0)*tv*tl/max(mean,1e-6);
    if (c <= 0) return base;
    float3 multiple = ms*((1-s.weave.x)*v.x*a.x/max(v.z,1e-7));
    if (s.weave.x == 0) return base + multiple;
    float3 h = normalize(s.v+l);
    float nh = saturate(dot(s.n,h));
    float exponent = 1/rough;
    float distribution = (2+exponent)*pow(max(0,1-nh*nh),0.5*exponent);
    float projected = nl*fv.x + s.nv*fl.x - s.nv*nl;
    float3 sheen = sheenColor(s)*(distribution / max(8*projected,1e-7));
    return base + multiple + sheen;
}

float3 sharpResponse(SurfaceBRDF s, float3 l, float cap = 0) {
    return (1-s.weave.x) * evaluateSingle(s,l,cap)*sheenUnderlying(s,dot(s.n,l));
}

float3 broadProjected(SurfaceBRDF s, float3 l) {
    if (thinSheet(s)) return sheetBroad(s,l)*abs(dot(s.n,l));
    float nl = saturate(dot(s.n,l));
    return broadResponse(s,nl)*nl;
}

// Transmission is diffuse. Rays hitting a sheet still see an occluder.
// Launch reverse-side radiance samples from the opposite geometric offset.
bool sideMatches(SurfaceBRDF s, float3 face, float3 l) {
    if (thinSheet(s) && dot(face,l) < 0) return backWeight(s) > 0 && dot(s.n,l) < 0;
    return dot(face,l) > 0 && topCosine(s,l) > 0;
}

float3 incidentFace(float3 face, float3 direction) {
    return dot(face,direction) < 0 ? -face : face;
}
