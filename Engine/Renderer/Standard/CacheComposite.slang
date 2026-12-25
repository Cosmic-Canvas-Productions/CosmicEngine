#pragma once
#include "LightTargets.slang"

SurfaceBRDF makeBRDF(float3 p, float3 face, float3 n, float3 base, float4 properties, out float rough,
                    float4 reflectance, SurfaceLayer clear = (SurfaceLayer)0) {
    bool glass = round(properties.a * 255) == 1;
    rough = glass ? 0.12 : clamp(properties.x, 0.08, 1);
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.v = towardCamera(object.eyeTime.xyz,p);
    s.n = dot(s.v, n) > 0.0001 ? n : face;
    s.nv = max(0.0001, saturate(dot(s.n, s.v)));
    s.f0 = glass ? float3(0.04) : materialF0(base,properties.y,reflectance);
    s.diffuse = glass ? float3(0) : base * (1 - properties.y);
    s.alphaSquared = rough * rough * rough * rough;
    configureLayers(s,face,round(properties.a*255),properties.y,loadFilm(properties.z));
    applyInterface(s,clear,base,properties.y,reflectance);
    return s;
}

[noinline]
float3 integratedSpecular(SurfaceBRDF s, float rough, out float coatEnergy) {
    float3 dry = max(0.001,(1-s.weave.x)*singleAlbedo(s.f0,ggxResponse(s.nv,rough).xy,s.edgeLoss));
    if (hasSheen(s.clear)) dry*=lowerWeight(s,sheenEnergy(s,s.nv));
    coatEnergy = 0;
    if (s.wet > 0) {
        float film = filmResponse(dot(s.coat,s.v)).a;
        coatEnergy = s.wet * film;
        dry = lerp(dry,float3(film),s.wet);
    }
    if (s.clear.amount > 0) {
        float top = clearWeight(s.clear,s.v);
        dry = lerp(dry,float3(clearAlbedo(s)),top);
        coatEnergy *= 1-top;
    }
    return max(0.001,dry);
}

[noinline]
float3 integratedSpecular(SurfaceBRDF s, float rough) {
    float unused;
    return integratedSpecular(s,rough,unused);
}

[noinline]
float3 integratedFront(SurfaceBRDF s, float rough, out float3 back) {
    back = 0;
    if (thinSheet(s)) {
        SheetAlbedo a = sheetAlbedo(s,rough,false);
        float lower=1-clearWeight(s.clear,s.v);
        back = a.back*lower;
        return a.front*lower;
    }
    float3 dry = broadAlbedo(s,ggxResponse(s.nv,rough));
    if (s.wet > 0) dry = lerp(dry,filmDiffuse(s),s.wet);
    return dry*(1-clearWeight(s.clear,s.v));
}

float3 integratedDiffuse(SurfaceBRDF s, float rough) {
    float3 back;
    float3 front = integratedFront(s,rough,back);
    return front + back;
}

// At the horizon the disk center alone would drop all front lighting.
// Match the visible part's mean projected cosine, preserving azimuth.
float3 filteredSunResponse(SurfaceBRDF s) {
    float3 l = solarAxis();
    float t = dot(s.n,l);
    if (s.wet <= 0 && !thinSheet(s) && abs(t) < sourceSine()) {
        // Dry materials keep the unperturbed face in coat.
        float c = sunCosine(t,dot(s.coat,l));
        l = (l - s.n*t)*sqrt((1-c*c)/(1-t*t)) + s.n*c;
    }
    return evaluateDirect(s,l,sourceCap());
}

float4 compositeLight(int3 coord, SurfaceBRDF s, float rough, float kind, float alpha, float3 lampScale, float occlusion) {
    float4 diffuse = diffuseImage.Load(coord);
    float4 glossy = glossyImage.Load(coord);
    float4 direct = filteredLocal.Load(coord);
    if (camera.debug == 44) {
        // Count only mixed indirect rays. Dedicated sharp reflections and
        // visibility samples have independent budgets.
        float3 tint = direct.a < 0 ? float3(0.55,0.1,1) :
                      direct.a == 1 ? float3(0,0.75,0.45) :
                      direct.a == 2 ? float3(1,0.45,0.03) :
                      direct.a == 3 ? float3(0,0.85,1) :
                      direct.a == 4 ? float3(0.1,0.4,1) :
                      direct.a > 4 ? float3(1,0.1,0.6) : float3(0);
        return float4(tint,1);
    }
    // Filter the stochastic geometric shadow. Apply the current frame's
    // continuous weather field afterwards, without a second temporal lag.
    float3 sunlight = grid[0].photometry.x * solarTint();
    if (grid[0].medium.x > 0 || grid[0].skyColor.w > 0) {
        float2 uv = (float2(coord.xy) + 0.5) * camera.texel;
        float4 p = mul(camera.inverseViewProjection, float4(uv * 2 - 1, sceneDepth.Load(coord), 1));
        direct.a *= weatherTransmission(p.xyz / p.w);
        sunlight *= pathBeam(p.xyz / p.w, solarAxis(), rayReach());
    }
    float3 energy = integratedSpecular(s, rough);
    float3 diffuseTerm = diffuse.rgb * integratedDiffuse(s, rough);
    float3 specularTerm = glossy.rgb * energy;
    if (camera.debug >= 23) {
        if (camera.debug == 25) return float4(float3(floor(lightGuide.Load(coord).w) / 48), 1);
        if (camera.debug == 26) {
            float sigma = sqrt(max(diffuseMoment(diffuse.w) - square(brightness(diffuse.rgb)), 0));
            return float4(float3(sigma / (0.2 + sigma)), 1);
        }
        if (camera.debug == 27 || camera.debug == sunReferenceView) return float4(float3(direct.a), 1);
        float3 value = camera.debug == 23 ? diffuseTerm : specularTerm;
        return float4(value / (0.08 + value), 1);
    }
    if (kind == 2) return float4(0,0,0,alpha);
    float3 sunTerm = exposed(sunlight * filteredSunResponse(s) * direct.a);
    return float4(cameraColor(sunTerm + direct.rgb * lampScale + (diffuseTerm + specularTerm)*occlusion), alpha);
}
