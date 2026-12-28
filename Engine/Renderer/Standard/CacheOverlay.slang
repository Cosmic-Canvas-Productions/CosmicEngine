#include "Standard.slang"
#include "Deferred.slang"
#include "CacheGather.slang"

// Shallow decal geometry reuses the filtered incident lighting on its host.
// Reapply this layer's albedo, normal and roughness before alpha compositing.
// The overlay pipelines only read depth. Reject hidden fragments before
// their reflection, lighting and visibility queries.
float4 cacheOverlayFragment(uint id,Varyings input,bool front,uint sampleMask,out float3 factors) {
    factors=1;
    float4 layer = materials[object.materialIndex];
    uint mode=rasterTopology();
    bool pane=mode<3 && transmissionPass==0 && layer.y==1;
    float3 face=0,n=0,view=towardCamera(object.eyeTime.xyz,input.world);
    float4 base=0, lighting=0, reflectance=0, surface=0, maps=0;
    SurfaceLayer clear=(SurfaceLayer)0;
    float2 response=0;
    float alpha=0;
    if (pane) {
        face=n=paneFace(input);
        if (sampleMask==0) return 0;
        response=paneResponse(layer,dot(-view,n));
    } else {
        MaterialExtras extra = materialExtras(object.materialIndex);
        extra.inputs=rasterInputs(input.additional,input.tangent,object.materialIndex);
        if (mode==0 && !visibleFace(object.materialIndex,front,instances[id])) discard;
        float4 tx = ddx(input.uv), ty = ddy(input.uv);
        float3 normalDx=mode==0 ? ddx(input.world) : 0;
        float3 normalDy=mode==0 ? ddy(input.world) : 0;
        // The deferred pass is single-sampled. Uncovered lanes still
        // supply quad derivatives through this point. All later texture
        // reads use explicit gradients or levels, including ray hits.
        if (sampleMask==0) return 0;
        base = materialBase(layer.x,input.uv,tx,ty,extra) * input.tint;
        base.a*=angularOpacity(extra,input.normal,view);
        if (mode>=3) {
            if (!coveredSample(layer,input.uv,input.tint.a,extra,base.a)) discard;
            float3 rgb=base.rgb;
            if (!usesUnlitColor(layer)) rgb+=sampledLighting(input.uv,tx,ty,extra).rgb;
            float coverage=overlayCoverage(layer,base.a);
            factors=coverage;
            return float4(cameraColor(rgb),coverage);
        }
        if (transmissionPass==0 && usesUnlitColor(layer)) {
            return float4(cameraColor(base.rgb),overlayCoverage(layer,base.a));
        }
        // Ordinary blending preserves the destination with zero source alpha.
        // Transmission writes only RGB and uses source alpha as the destination
        // multiplier, so its identity is zero reflection and a factor of one.
        alpha=transmissionPass!=0 ? 1 : overlayCoverage(layer,base.a);
        if (transmissionPass!=0) {
            if (!coveredSample(layer,input.uv,input.tint.a,extra,base.a)) discard;
            if (transmissionOpacity(layer,base.a)==0) return float4(0,0,0,1);
        } else if (alpha==0) return 0;
        SubstrateSamples samples;
        maps = materialSurface(layer.x,input.uv,tx,ty,extra,reflectance,samples);
        lighting = sampledLighting(input.uv,tx,ty,extra);
        face = faceCamera(input.normal, input.world);
        float3 geometric = face;
        n = mappedNormal(face,normalDx,normalDy,
                         textureDx(tx,extra,extra.sampling.z),textureDy(ty,extra,extra.sampling.z),maps.xy,input.tangent);
        float3 plane = cross(normalDx,normalDy);
        if (dot(plane,plane) > 1e-24) face = faceCamera(plane,input.world);
        n = validShadingNormal(n,face,view);
        clear = readInterface(input.uv,tx,ty,extra,geometric,normalDx,normalDy,face,view,id,samples);
        lighting.rgb *= 1-clearWeight(clear,view);
        surface=float4(maps.zw,0,(transmissionPass!=0 ? 8 : layer.y)/255);
    }
    float4 lit;
#ifdef COSMIC_FILTER
    if (transmissionPass==0 && layer.y==3) {
        // A projected decal can reuse the host's filtered incident field.
        float rough;
        SurfaceBRDF s = makeBRDF(input.world,face,n,base.rgb,surface,rough,reflectance,clear);
        int3 coord = int3(int2(input.clip.xy),0);
        float3 lampScale = clamp((base.rgb + 0.04) / (baseImage.Load(coord).rgb + 0.04), 0.1, 4);
        lit = compositeLight(coord,s,rough,layer.y,alpha,lampScale,lighting.a);
    } else
#endif
    {
        // Transparent geometry need not have an opaque host behind it.
        // Query the incident field at the actual surface for both routes.
        lit = cacheLighting(input.clip.xy,input.world,face,n,base,surface,alpha,lighting.a,reflectance,clear,pane,response);
        if (pane) return lit;
    }
    if (camera.debug==0 || layer.y==7 || transmissionPass!=0)
        lit.rgb = cameraColor(lit.rgb + exposed(lighting.rgb*grid[0].photometry.w));
    if (transmissionPass!=0)
        return transmissionOverlay(layer,base,lit.rgb,
            transmittedColor(clear,n,view,base.rgb,maps.w,reflectance),transmissionRoughness(maps.z,clear.ior),
            input.world,n,view,face,input.clip.xy,clear,factors);
    return lit;
}

[shader("fragment")]
[earlydepthstencil]
float4 cacheOverlayPS(nointerpolation uint id : TEXCOORD11, Varyings input, bool front : SV_IsFrontFace,
                      uint sampleMask : SV_Coverage) : SV_Target {
    float3 unused;
    return cacheOverlayFragment(id,input,front,sampleMask,unused);
}

[shader("fragment")]
[earlydepthstencil]
DualTransmission dualCacheOverlayPS(nointerpolation uint id : TEXCOORD11, Varyings input, bool front : SV_IsFrontFace,
                                    uint sampleMask : SV_Coverage) {
    float3 factors;
    float4 color=cacheOverlayFragment(id,input,front,sampleMask,factors);
    DualTransmission result={color,float4(factors,1)};
    return result;
}
