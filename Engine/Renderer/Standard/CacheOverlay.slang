#include "Standard.slang"
#include "Deferred.slang"
#include "CacheGather.slang"

// Shallow decal geometry reuses the filtered incident lighting on its host.
// Reapply this layer's albedo, normal and roughness before alpha compositing.
[shader("fragment")]
float4 cacheOverlayPS(Varyings input) : SV_Target {
    float4 layer = materials[object.materialIndex];
    if (layer.y == 1) {
        float3 n = paneFace(input);
        float3 incident = normalize(input.world-object.eyeTime.xyz);
        float2 rt = paneResponse(layer,dot(incident,n));
        float3 direction = reflect(incident,n);
        SampleSequence rng = sequenceAt(uint2(input.clip.xy),camera.phase,8213);
        float3 origin = rayStart(input.world,n);
        float3 mirror = 0;
        uint route = 0;
        [loop] do {
            float distance;
            uint next;
            RadiancePath path = followPanes(origin,direction,rng,true,route,next);
            mirror += glossyReceiver(path,length(origin-object.eyeTime.xyz),0,rng,distance,true);
            route = next;
        } while (route != 0);
        return paneBlend(rt,exposed(mirror));
    }
    float3 uv = float3(input.uv, layer.x);
    float4 base = materialColor(uv);
    float4 maps = materialSurface(uv);
    float3 face = faceCamera(input.normal, input.world);
    float3 n = mappedNormal(face, ddx(input.world), ddy(input.world), ddx(input.uv), ddy(input.uv), maps.xy);
    float3 plane = cross(ddx(input.world),ddy(input.world));
    if (dot(plane,plane) > 1e-24) face = faceCamera(plane,input.world);
    n = validShadingNormal(n,face,normalize(object.eyeTime.xyz-input.world));
#ifndef COSMIC_FILTER
    // Probe the same incident field as the opaque raw gather. The forward
    // fallback uses an unobstructed environment, which lights dirt in shade.
    return cacheLighting(input.clip.xy,input.world,face,n,base,float4(maps.zw,0,layer.y/255),
                         decalCoverage(layer,base.a));
#else
    float rough;
    SurfaceBRDF s = makeBRDF(input.world, face, n, base.rgb, float4(maps.zw, 0, layer.y/255), rough);
    int3 coord = int3(int2(input.clip.xy),0);
    float3 lampScale = clamp((base.rgb + 0.04) / (baseImage.Load(coord).rgb + 0.04), 0.1, 4);
    return compositeLight(coord, s, rough, layer.y, decalCoverage(layer,base.a), lampScale);
#endif
}
