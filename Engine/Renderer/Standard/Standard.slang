struct ObjectData {
    float4x4 viewProjection;
    float4 eyeTime;
    uint materialIndex;
#ifdef COSMIC_GROUPED_GATHER
    uint tileX, tileY, tilePixels;
#endif
#ifdef COSMIC_REFERENCE
    uint sampleBase, sampleCount, bounces;
    uint firstSample, seed;
    float apertureRadius, focusDistance, historyScale;
    uint blades;
    float pupilRotation, pupilAspect;
#endif
};

[[vk::push_constant]] ConstantBuffer<ObjectData> object;
#include "Coverage.slang"
[[vk::binding(1, 0)]] Sampler2DArray<float4> surfaceMap;
[[vk::binding(8, 0)]] Sampler2DArray<float4> coarsePaint;
[[vk::binding(9, 0)]] Sampler2DArray<float4> coarseSurface;
[[vk::binding(11, 0)]] Sampler2DArray<float4> halfPaint;
[[vk::binding(12, 0)]] Sampler2DArray<float4> halfSurface;

[vk::constant_id(2706)]
const uint streamTextures = 0;

// Negative indices select the permanent tail. Bit 23 in an integer
// address selects mip 1 in the tiered pool. Normalized UV gradients let
// the sampler use the active extent for both LOD and anisotropy.
static const float halfAddress = 8388608.0;
float4 materialColor(float3 uv, float2 tx, float2 ty) {
    if (streamTextures != 0 && uv.z < 0)
        return coarsePaint.SampleGrad(float3(uv.xy,-uv.z-1),tx,ty);
    if (streamTextures == 2 && uv.z >= halfAddress)
        return halfPaint.SampleGrad(float3(uv.xy,uv.z-halfAddress),tx,ty);
    return paint.SampleGrad(uv,tx,ty);
}
float4 materialSurface(float3 uv, float2 tx, float2 ty) {
    if (streamTextures != 0 && uv.z < 0)
        return coarseSurface.SampleGrad(float3(uv.xy,-uv.z-1),tx,ty);
    if (streamTextures == 2 && uv.z >= halfAddress)
        return halfSurface.SampleGrad(float3(uv.xy,uv.z-halfAddress),tx,ty);
    return surfaceMap.SampleGrad(uv,tx,ty);
}

// Forward and overlay draws have a uniform material and implicit gradients.
float4 materialColor(float3 uv) {
    if (streamTextures != 0 && uv.z < 0)
        return coarsePaint.Sample(float3(uv.xy,-uv.z-1));
    if (streamTextures == 2 && uv.z >= halfAddress)
        return halfPaint.Sample(float3(uv.xy,uv.z-halfAddress));
    return paint.Sample(uv);
}
float4 materialSurface(float3 uv) {
    if (streamTextures != 0 && uv.z < 0)
        return coarseSurface.Sample(float3(uv.xy,-uv.z-1));
    if (streamTextures == 2 && uv.z >= halfAddress)
        return halfSurface.Sample(float3(uv.xy,uv.z-halfAddress));
    return surfaceMap.Sample(uv);
}
[[vk::binding(2, 0)]] Sampler2D<float> sunDepth;

#include "InstanceData.slang"
[[vk::binding(0, 1)]] StructuredBuffer<InstanceData> instances;

#include "Lighting.slang"
#ifdef COSMIC_VOXEL
#include "IrradianceVolume.slang"
#ifdef COSMIC_RAY_QUERY
#include "VolumeDirect.slang"
#endif
#endif

float3 lightSpace(float3 world) {
    return mul(grid[0].shadow, float4(world, 1)).xyz;
}

[shader("vertex")]
float4 shadowVS(float3 position : POSITION, uint slot : SV_VulkanInstanceID) : SV_Position {
    float3 world = mul(instances[slot].world, float4(position, 1)).xyz;
    return float4(lightSpace(world), 1);
}

struct ShadowUV {
    float4 clip : SV_Position;
    float2 uv;
};

[shader("vertex")]
ShadowUV cutoutShadowVS(float3 position : POSITION, float2 uv : TEXCOORD0, uint slot : SV_VulkanInstanceID) {
    float3 world = mul(instances[slot].world, float4(position,1)).xyz;
    ShadowUV hit = {float4(lightSpace(world),1),uv};
    return hit;
}

[shader("fragment")]
void cutoutShadowPS(ShadowUV hit) {
    if (!covered(materials[object.materialIndex],hit.uv)) discard;
}

struct Varyings {
    float4 clip : SV_Position;
    float3 world;
    float3 normal;
    float2 uv;
};

Varyings sceneVertex(float3 position, float3 normal, float2 uv, uint slot) {
    Varyings output;
    output.world = mul(instances[slot].world, float4(position, 1)).xyz;
    output.normal = normalize(mul(instances[slot].normal, float4(normal, 0)).xyz);
    output.uv = uv;
    output.clip = mul(object.viewProjection, float4(output.world, 1));
    return output;
}

[shader("vertex")]
Varyings standardVS(float3 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0,
                  uint slot : SV_VulkanInstanceID, out nointerpolation uint id : TEXCOORD3) {
    id = slot;
    return sceneVertex(position,normal,uv,slot);
}

// Filtered overlays inherit lighting from the receiver. They do not need
// the per-instance ID used by emissive materials in the forward pass.
[shader("vertex")]
Varyings cacheOverlayVS(float3 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0,
                        uint slot : SV_VulkanInstanceID) {
    return sceneVertex(position,normal,uv,slot);
}

float visibility(float3 p, float3 normal) {
    float3 clip = lightSpace(p + normal * 0.014);
    float2 uv = 0.5 + 0.5 * clip.xy;
    if (any(uv < 0) || any(uv > 1)) return 1;
    float sum = 0;
    [unroll] for (int i = -1; i <= 1; ++i)
        [unroll] for (int j = -1; j <= 1; ++j)
            sum += sunDepth.SampleLevel(uv + float2(i,j) / 4096.0, 0) > clip.z - 0.00026 ? 1.0 : 0.0;
    return sum / 9.0;
}

// Invert the UV Jacobian up to a common scale. Orthogonalize dP/du
// against the interpolated normal. The signs of the UV and position
// determinants keep both increasing texture axes on mirrored islands,
// back faces and arbitrary ray footprints. UV density must not change
// the strength of the perturbation.
float3 mappedNormal(float3 n, float3 dx, float3 dy, float2 tx, float2 ty, float2 encoded) {
    float uvArea = tx.x*ty.y-ty.x*tx.y;
    float2 u = float2(tx.x,ty.x), v = float2(tx.y,ty.y);
    float3 plane = cross(dx,dy);
    float facing = dot(plane,n);
    float3 axis = dx*ty.y-dy*tx.y;
    float3 b = cross(n,axis);
    float bb = dot(b,b);
    if (uvArea*uvArea <= 1e-10*dot(u,u)*dot(v,v) ||
        facing*facing <= 1e-10*dot(plane,plane) || bb <= 1e-10*dot(axis,axis)) return n;
    b *= rsqrt(bb);
    float3 tangent = (uvArea < 0 ? -1 : 1)*cross(b,n);
    float3 bitangent = facing < 0 ? -b : b;
    float2 xy = encoded*2-1;
    float z = sqrt(max(1-dot(xy,xy),0));
    return normalize(n*z + tangent*xy.x - bitangent*xy.y);
}

// Project out changes in the length of the interpolated normal. Estimate
// its angular spread within a pixel, then add variance in slope space.
float filteredRoughness(float rough, float3 normal, float3 nx, float3 ny, float width = 1) {
    float scale = rcp(max(dot(normal,normal),.25));
    float2 axial = float2(dot(normal,nx),dot(normal,ny));
    float spread = (dot(nx,nx)+dot(ny,ny)-scale*dot(axial,axial))*scale;
    // A circular GGX fit to a pixel box. Bound the contribution of
    // nearly edge-on triangles and preserve a flat surface exactly.
    float variance = min(.12*spread*width*width, .01);
    float alpha = max(rough*rough, .08*.08);
    return variance > 1e-9 ? sqrt(sqrt(min(1,alpha*alpha+variance))) : rough;
}

float3 validShadingNormal(float3 n, float3 face, float3 view) {
    // Do not discard the whole tangent component when quantization
    // puts a normal just outside the disk or it crosses the silhouette.
    // The face points toward the viewer, so lifting toward the view
    // cannot undo the first correction.
    float nf = dot(n,face), nv = dot(n,view);
    if (nf >= 0.01 && nv >= 0.0001) return n;
    n += face * max(0,0.01-nf);
    n += view * max(0,0.0001-dot(n,view));
    return dot(n,n) > 1e-12 ? normalize(n) : face;
}

[shader("fragment")]
float4 skyPS(float2 uv : TEXCOORD0) : SV_Target {
    return skyRadiance(uv, abs(float2(ddx(uv.x),ddy(uv.y))), object.viewProjection, object.eyeTime.xyz);
}

float sunVisibility(float3 p, float3 face, float rotation) {
#ifdef COSMIC_RAY_QUERY
    if (dot(face, solarAxis()) <= 0) return 0;
    uint count = 8;
#ifdef COSMIC_VOXEL
    // Rotate the disk strata under temporal AA. Cuts and unfiltered
    // views retain the full eight directions.
    if ((camera.flags & 1u) != 0 && camera.phase > 0) {
        count = 2*camera.raySamples;
        rotation = frac(rotation + float(camera.phase & 4095u)*.61803398875);
    }
#endif
    return weatherTransmission(p) * sourceVisibility(rayStart(p,face), solarAxis(), sourceSine(), 150.0, rotation, count);
#else
    return weatherTransmission(p) * visibility(p, face);
#endif
}

// A decal stores transmittance in the alpha channel. The material
// provides the maximum overlay opacity.
float decalCoverage(float4 material, float alpha) {
    return saturate(material.z * (1-alpha));
}

// The same sky and bounce estimate applies to a primary surface and
// to the material seen through a specular pane, including thin sheets.
float3 environmentLight(SurfaceBRDF s, float3 p, float3 geometric, float rough,
                        float diffuseVisibility, float3 sunlight) {
    float3 r = reflect(-s.v,s.n);
    float4 table = ggxResponse(s.nv,rough);
    float3 mirror = singleAlbedo(s.f0,table.xy);
    float3 front = broadAlbedo(s.f0,s.diffuse,table), back = 0;
    if (thinSheet(s)) {
        SheetAlbedo a = sheetAlbedo(s,rough,false);
        front = a.front;
        back = a.back;
        mirror = a.single;
    }
    float3 specular = skyLookup(r,rough*9) * mirror;
    float3 diffuse = front * diffuseSky(s.n) * diffuseVisibility;
    if (thinSheet(s)) {
        diffuse += back * diffuseSky(-s.n);
    } else if (s.wet > 0) {
        float3 waterSky = skyLookup(reflect(-s.v,s.coat),grid[0].film.z*9);
        float3 film = filmDiffuse(s);
        float fresnel = filmResponse(dot(s.v,s.coat)).a;
        specular = lerp(specular,waterSky*fresnel,s.wet);
        diffuse = lerp(diffuse,film*diffuseSky(s.coat)*diffuseVisibility,s.wet);
        mirror = lerp(mirror,float3(fresnel),s.wet);
        front = lerp(front,film,s.wet);
    }
#ifdef COSMIC_VOXEL
    IrradianceSample light = probeLighting(p,geometric);
    float3 axis = s.wet > 0 ? normalize(lerp(s.n,s.coat,s.wet)) : s.n;
    float alpha = lerp(rough*rough,grid[0].film.z*grid[0].film.z,s.wet);
    float3 access = light.visibility(axis);
    float3 reflected = reflect(-s.v,axis);
    float3 glossy = lerp(light.visibility(reflected),access,alpha);
    float3 ambient = diffuse*access+specular*glossy;
    if (thinSheet(s)) ambient += back*diffuseSky(-s.n)*(light.visibility(-s.n)-access);
    // The cosine kernel attenuates the first directional band by 2/3.
    // Undo that factor for a mirror, blending to diffuse at high roughness.
    float3 lobe = lerp(1.5*reflected,axis,alpha);
    float3 reflection = front*light.bounce(axis)*diffuseVisibility + back*light.bounce(-axis)
                      + mirror*light.bounce(lobe);
    float3 lamps = front*light.lamps(axis)*diffuseVisibility + back*light.lamps(-axis)
                 + mirror*light.lamps(lobe);
    return ambient*grid[0].photometry.y + (reflection*sunlight*weatherTransmission(p) + lamps)/pi;
#else
    return (diffuse + specular) * grid[0].photometry.y;
#endif
}

float4 shadeSurface(float3 p, float3 geometric, float3 n, float4 base,
                    float roughness, float metal, float kind, float depth,
                    float diffuseVisibility = 1.0, bool directOnly = false, float2 pixel = float2(0),
                    bool lampsOnly = false, float wet = 0) {
    if (kind == 5) return float4(visibleEmitter(base.a), depth);
    if (kind == 2) return float4(exposed(grid[0].photometry.w * 13000 * float3(1.63, 0.88, 0.32)), depth);
    bool glass = kind == 1;
    float rough = glass ? 0.12 : clamp(roughness, 0.08, 1.0);
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.n = glass ? geometric : n;
    s.v = normalize(object.eyeTime.xyz - p);
    s.nv = max(saturate(dot(s.n,s.v)), 0.0001);
    s.f0 = glass ? float3(0.04) : lerp(float3(0.04), base.rgb, metal);
    s.diffuse = glass ? float3(0) : base.rgb * (1-metal);
    s.alphaSquared = rough * rough * rough * rough;
    configureLayers(s,geometric,kind,metal,wet);
    float3 sunlight = grid[0].photometry.x * solarTint();
    float2 rotation = 0;
#ifndef COSMIC_RAY_QUERY
    if (lampsOnly)
#endif
        rotation = float2(sampleRotation(pixel),sampleRotation(pixel.yx+7));
#if defined(COSMIC_RAY_QUERY) && defined(COSMIC_VOXEL)
    float3 direct = volumeLampsAt(s,p,geometric,uint2(pixel));
#else
    float3 direct = localLights(s, p, object.viewProjection, geometric, rotation, true, 4, lampsOnly);
#endif
    bool litSide = thinSheet(s) ? sideMatches(s,geometric,solarAxis()) : topCosine(s,solarAxis()) > 0;
    if (!lampsOnly && litSide && grid[0].photometry.x > 0) {
        float3 side = thinSheet(s) ? incidentFace(geometric,solarAxis()) : geometric;
        direct += evaluateDirect(s,solarAxis(),sourceCap()) * sunlight * sunVisibility(p,side,rotation.x) * pathBeam(p,solarAxis(),150);
    }
    if (directOnly) return float4(exposed(direct), depth);

    float3 indirect = environmentLight(s,p,geometric,rough,diffuseVisibility,sunlight);
    return float4(exposed(direct + indirect), depth);
}

float3 faceCamera(float3 normal, float3 p) {
    float3 n = normalize(normal);
    return dot(n, object.eyeTime.xyz - p) < 0 ? -n : n;
}

// The direct-light overlay sees geometry outside the camera frustum,
// where the camera's cluster list would omit valid light sources.
#ifdef COSMIC_PANE_DIRECT
#include "Deferred.slang"
#include "RayMaterial.slang"
#include "Transport.slang"
#include "LightSampling.slang"
#include "PaneTransport.slang"

float3 directReceiver(RadiancePath path, float2 pixel, inout SampleSequence rng) {
    if (!path.hit.valid()) return pathResult(path,pathEnvironment(path,true),rng);
    RayMaterial hit = rayMaterial(path.hit,path.direction,
                                  clamp((path.distance+path.hit.t)*camera.texel.y,0.001,0.1));
    if (hit.kind == 2 || hit.kind == 5) return pathResult(path,pathEmission(path,true),rng);
    float3 p = path.origin+path.direction*path.hit.t;
    SurfaceBRDF b = rayBRDF(hit,-path.direction);
    float3 value = offscreenLights(b,p,hit.face,camera.pointCount,rng,false);
    if (grid[0].photometry.x > 0 && sideMatches(b,hit.face,solarAxis())) {
        float3 side = incidentFace(hit.face,solarAxis());
        value += evaluateDirect(b,solarAxis(),sourceCap()) * solarTint() * grid[0].photometry.x *
                 sunVisibility(p,side,sampleRotation(pixel)) * pathBeam(p,solarAxis(),150);
    }
#ifdef COSMIC_VOXEL
    value += environmentLight(b,p,hit.face,hit.rough,1,solarTint()*grid[0].photometry.x);
#else
    float4 table = ggxResponse(b.nv,hit.rough);
    float3 diffuse = broadAlbedo(b.f0,b.diffuse,table) * diffuseSky(b.n);
    float3 specular = skyLookup(reflect(-b.v,b.n),hit.rough*9) * singleAlbedo(b.f0,table.xy);
    value += (diffuse+specular)*grid[0].photometry.y;
#endif
    return pathResult(path,value,rng);
}

float3 directReflection(float3 origin, float3 direction, float2 pixel) {
    SampleSequence rng = sequenceAt(uint2(pixel),camera.phase,8213);
    float3 result = 0;
    uint route = 0;
    [loop] do {
        uint next;
        RadiancePath path = followPanes(origin,direction,rng,true,route,next);
        result += directReceiver(path,pixel,rng);
        route = next;
    } while (route != 0);
    return result;
}
#endif

// Use the original triangle plane, including nonuniform scales and
// mirrored transforms. Importer split normals are for smooth shading.
float3 paneFace(Varyings input) {
    float3 n = cross(ddx(input.world),ddy(input.world));
    return faceCamera(dot(n,n) > 1e-24 ? n : input.normal,input.world);
}

[shader("fragment")]
float4 standardPS(nointerpolation uint id : TEXCOORD3, Varyings input, bool front : SV_IsFrontFace) : SV_Target {
    float4 material = materials[object.materialIndex];
    if (material.y == 1) {
        float3 n = paneFace(input);
        float3 incident = normalize(input.world-object.eyeTime.xyz);
        float2 rt = paneResponse(material,dot(incident,n));
        float3 direction = reflect(incident,n);
#ifdef COSMIC_PANE_DIRECT
        float3 mirror = directReflection(rayStart(input.world,n),direction,input.clip.xy);
#else
        float3 mirror = visibleSky(direction)*grid[0].photometry.y + diskRadiance(input.world,direction);
#endif
        return paneBlend(rt,exposed(mirror));
    }
    float3 uv = float3(input.uv, material.x);
    float4 base = materialColor(uv);
    if (material.y == 5) base.a = front ? emitterCode(id)/255.0 : 0;
    float4 packed = materialSurface(uv);
    packed.z = filteredRoughness(packed.z,input.normal,ddx(input.normal),ddy(input.normal));
    if (!covered(material,input.uv)) discard;
    float3 geometric = faceCamera(input.normal, input.world);
    float3 n = mappedNormal(geometric, ddx(input.world), ddy(input.world), ddx(input.uv), ddy(input.uv), packed.xy);
    float3 plane = cross(ddx(input.world), ddy(input.world));
    float3 face = dot(plane,plane) > 1e-24 ? faceCamera(plane, input.world) : geometric;
    n = validShadingNormal(n,face,normalize(object.eyeTime.xyz-input.world));
    float layer = layerWeight(material,input.world,face,packed.w);
    float alpha = material.y == 3 ? decalCoverage(material,base.a) : 1.0/input.clip.w;
    return shadeSurface(input.world, layer > 0 || sheetKind(material.y) ? face : geometric, n,
                        base,packed.z,metalContent(material.y,packed.w),material.y,alpha,1.0,false,input.clip.xy,false,layer);
}
