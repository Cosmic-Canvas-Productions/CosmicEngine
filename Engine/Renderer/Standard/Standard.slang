struct ObjectData {
    float4x4 viewProjection;
    float4 eyeTime;
    uint materialIndex;
#if !defined(COSMIC_GROUPED_GATHER) && !defined(COSMIC_REFERENCE)
    uint transmissionChannel;
#endif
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
[[vk::binding(9, 0)]] Sampler2DArray<float4> coarseSurface;
[[vk::binding(12, 0)]] Sampler2DArray<float4> halfSurface;
[[vk::binding(14, 0)]] Sampler2DArray<float4> surfaceLighting;

// A game can replace just one texture without changing the UV layout
// or authored transforms of its imported layer.
// Select exactly the same stream and footprint for resident and native maps.
struct MapCoordinates {
    float2 uv, tx, ty;
};
MapCoordinates mapCoordinates(float4 uv,float4 tx,float4 ty,MaterialExtras extra,uint flags) {
    MapCoordinates coords;
    coords.uv=textureUV(uv,extra,flags);
    coords.tx=textureDx(tx,extra,flags);
    coords.ty=textureDy(ty,extra,flags);
    return coords;
}
[noinline]
float4 surfaceLayer(float layer, MapCoordinates coords, uint flags) {
    uint bits = flags & 255u;
    if (streamTextures != 0 && layer < 0)
        return sampleConfigured(coarseSurface,float3(coords.uv,-layer-1),coords.tx,coords.ty,bits);
    if (streamTextures == 2 && layer >= halfAddress)
        return sampleConfigured(halfSurface,float3(coords.uv,layer-halfAddress),coords.tx,coords.ty,bits);
    return sampleConfigured(surfaceMap,float3(coords.uv,layer),coords.tx,coords.ty,bits);
}
float4 lightingLayer(float layer, MapCoordinates coords, uint flags) {
    return sampleConfigured(surfaceLighting,float3(coords.uv,layer),coords.tx,coords.ty,flags & 255u);
}
// Keep the diffuse and specular maps in their original UV domains. A
// metallic fraction cannot represent arbitrary colored dielectric F0.
[noinline]
float4 materialSurface(float layer, float4 uv, float4 tx, float4 ty, MaterialExtras extra,
                       out float4 reflectance,out SubstrateSamples samples) {
    // A raw packed surface replaces normal, roughness and metallic
    // values. Independent specular RGB stays in the source UV domain.
    bool native=(materialFeatures&4u)!=0 && (extra.flags&1u)!=0;
    reflectance=0;
    samples=(SubstrateSamples)0;
    if ((materialFeatures & 1u) == 0) {
        MapCoordinates primary = {uv.xy,tx.xy,ty.xy};
        return surfaceLayer(layer,primary,0);
    }
    if (native) {
        float4 value=nativeSurface(uv,tx,ty,extra,reflectance,samples);
        if (nativeSurfaceActive(extra)) return value;
    }
    uint samplerFlags = extra.sampling.y & 4095u;
    MapCoordinates coords = mapCoordinates(uv,tx,ty,extra,samplerFlags);
    float4 packed = surfaceLayer(layer,coords,samplerFlags);
    if (samplerFlags != extra.sampling.z)
        packed.xy = surfaceLayer(layer,mapCoordinates(uv,tx,ty,extra,extra.sampling.z),extra.sampling.z).xy;
    uint specularIndex = extra.sampling.y >> 12;
    if (reflectance.a==0 && specularIndex != 0)
        reflectance = float4(lightingLayer(float(specularIndex-1u),coords,samplerFlags).rgb,1);
    return packed;
}
[noinline]
float4 sampledLighting(float4 uv, float4 tx, float4 ty, MaterialExtras extra) {
    if ((materialFeatures & 1u) == 0) return float4(0,0,0,1);
    if ((materialFeatures&4u)!=0 && (extra.flags&1u)!=0 &&
        (nativeMap(extra,3)!=0 || nativeMap(extra,4)!=0))
        return nativeLighting(uv,tx,ty,extra);
    if (extra.lighting.w == 0) return float4(extra.lighting.rgb,1);
    float layer = extra.lighting.w-1;
    uint emission = extra.sampling.w & 4095u, occlusion = extra.sampling.w >> 12;
    float4 map = lightingLayer(layer,mapCoordinates(uv,tx,ty,extra,emission),emission);
    if (emission != occlusion)
        map.a = lightingLayer(layer,mapCoordinates(uv,tx,ty,extra,occlusion),occlusion).a;
    return float4(extra.lighting.rgb*map.rgb,map.a);
}
[[vk::binding(2, 0)]] Sampler2D<float> sunDepth;

#include "InstanceData.slang"
[[vk::binding(0, 1)]] StructuredBuffer<InstanceData> instances;

#define COSMIC_STANDARD_LAYERS 1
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
    float4 uv;
    float alpha;
    RasterUV additional;
    nointerpolation uint instanceID;
};

[shader("vertex")]
ShadowUV cutoutShadowVS(float3 position : POSITION, float4 uv : TEXCOORD0, uint slot : SV_VulkanInstanceID,
                        uint index : SV_VulkanVertexID) {
    float3 world = mul(instances[slot].world, float4(position,1)).xyz;
    ShadowUV hit = {float4(lightSpace(world),1),uv,vertexTint(index).a,directUVs(index,object.materialIndex),slot};
    return hit;
}

[shader("vertex")]
ShadowUV pulledCutoutShadowVS(uint slot : SV_VulkanInstanceID,uint corner : SV_VulkanVertexID) {
    RasterVertex v=pullVertex(corner);
    float3 world=mul(instances[slot].world,float4(v.position,1)).xyz;
    ShadowUV hit={float4(lightSpace(world),1),v.uv,vertexTint(v.index).a,v.additional,slot};
    return hit;
}

[shader("fragment")]
void cutoutShadowPS(ShadowUV hit, bool front : SV_IsFrontFace) {
    if (!visibleFace(object.materialIndex,front,instances[hit.instanceID]) ||
        !coveredRaster(materials[object.materialIndex],hit.uv,object.materialIndex,hit.alpha,
            rasterInputs(hit.additional,0,object.materialIndex))) discard;
}

RasterUV directUVs(uint index) {
    return directUVs(index,object.materialIndex);
}

struct Varyings {
    float4 clip : SV_Position;
    float3 world;
    float3 normal;
    float4 uv;
    float4 tint;
    float4 tangent;
    RasterUV additional;
};

Varyings sceneVertex(float3 position, float3 normal, float4 uv, uint slot, uint index, RasterUV extra) {
    Varyings output;
    output.world = mul(instances[slot].world, float4(position, 1)).xyz;
    output.normal = instanceNormal(instances[slot],normal);
    output.uv = uv;
    output.tint = vertexTint(index);
    output.tangent=vertexTangent(index,instances[slot].world);
    output.additional=extra;
    output.clip = mul(object.viewProjection, float4(output.world, 1));
    return output;
}

[shader("vertex")]
Varyings standardVS(float3 position : POSITION, float3 normal : NORMAL, float4 uv : TEXCOORD0,
                  uint slot : SV_VulkanInstanceID, uint index : SV_VulkanVertexID, out nointerpolation uint id : TEXCOORD11,
                        out float pointSize : SV_PointSize) {
    id = slot;
    pointSize=1;
    return sceneVertex(position,normal,uv,slot,index,directUVs(index));
}

[shader("vertex")]
Varyings pulledStandardVS(uint slot : SV_VulkanInstanceID, uint corner : SV_VulkanVertexID,
                          out nointerpolation uint id : TEXCOORD11, out float pointSize : SV_PointSize) {
    RasterVertex v=pullVertex(corner);
    id=slot;
    pointSize=1;
    return sceneVertex(v.position,v.normal,v.uv,slot,v.index,v.additional);
}

// Filtered overlays use the instance transform for authored sidedness.
[shader("vertex")]
Varyings cacheOverlayVS(float3 position : POSITION, float3 normal : NORMAL, float4 uv : TEXCOORD0,
                        uint slot : SV_VulkanInstanceID, uint index : SV_VulkanVertexID, out nointerpolation uint id : TEXCOORD11,
                        out float pointSize : SV_PointSize) {
    id = slot;
    pointSize=1;
    return sceneVertex(position,normal,uv,slot,index,directUVs(index));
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
float3 mappedNormal(float3 n, float3 dx, float3 dy, float2 tx, float2 ty, float2 encoded,float4 authored) {
    if ((materialAttributes&16u)!=0 && abs(authored.w)>1e-5) {
        float3 t=authored.xyz-n*dot(n,authored.xyz);
        float len=dot(t,t);
        if (len>1e-14) {
            t*=rsqrt(len);
            float3 b=cross(n,t)*(authored.w<0 ? -1 : 1);
            float2 xy=encoded*2-1;
            return normalize(n*sqrt(max(1-dot(xy,xy),0))+t*xy.x-b*xy.y);
        }
    }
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

// A 1.5 IOR preserves the historical 4% dielectric base reflectance.
// Explicit F0 from specular-glossiness remains independent of this path.
float interfaceF0(float ior) {
    float r = (ior-1)/(ior+1);
    return r*r;
}

void applyInterface(inout SurfaceBRDF s, SurfaceLayer layer, float3 base, float metal, float4 reflectance,
                    float slabDistance=0) {
    s.clear = layer;
    if (anisotropic(s)) {
        float3 t=layer.anisotropy.xyz;
        t-=s.n*dot(t,s.n);
        s.clear.anisotropy.xyz=dot(t,t)>1e-14 ? normalize(t) : tangentAxis(s.n);
    }
    if (layer.ior > 0 && layer.ior != 1.5 && reflectance.a==0)
        s.f0 = lerp(float3(interfaceF0(layer.ior)),transportFraction(base),metal);
    if (reflectance.a<0) {
        float strength=specularWeight(reflectance.a);
        s.edgeLoss=(1-strength)*(1-metal);
        s.dielectric=float2(colorPeak(reflectance.rgb),1+strength);
    } else if (reflectance.a==0 && metal>0 && metal<1) {
        // The metal has no diffuse lobe. Fresnel attenuation of the
        // remaining substrate depends on the dielectric alone.
        s.dielectric=float2(interfaceF0(layer.ior>0 ? layer.ior : 1.5),2);
    }
    if ((materialLayoutFeatures&(16u<<23))!=0 && layer.iridescence.z>0) {
        float strength=reflectance.a<0 ? specularWeight(reflectance.a) : 1;
        float3 f0=reflectance.a!=0 ? reflectance.rgb : float3(interfaceF0(layer.ior>0 ? layer.ior : 1.5));
        applyIridescence(s,base,metal,f0,strength);
    }
    // The Wavefront glass equations retain Kd while independently
    // passing transmitted light through Tf. Other substrates share energy.
    float opaque=layer.throughTint.w>=2 ? 1 : 1-layer.transmission;
    s.diffuse *= opaque*(1-layer.diffuseTransmission.a);
    s.clear.diffuseTransmission.rgb *= (1-metal)*(1-layer.transmission);
    // Scattering splits the transmitted part of the dielectric. The
    // opaque diffuse lobe and base-color tint stay independent of it.
    if (layer.scatter.a>0 && layer.transmission>0 && (!layer.volume || slabDistance>0)) {
        float g=layer.scatterAnisotropy;
        float3 front,back;
        if (!layer.volume) {
            float3 color=layer.scatter.rgb*layer.scatter.a;
            front=color*(.5*(1-g));
            back=color*(.5*(1+g));
        } else {
            // Rays sample free flight in the actual volume. Only the
            // raster camera path supplies an estimated slab distance.
            float3 depth=materialExtinction(layer.absorption)*min(slabDistance/layer.absorption.a,1e30);
            scatterSlab(depth,singleScatterAlbedo(layer.scatter,g),g,front,back);
        }
        float weight=(1-metal)*layer.transmission;
        s.diffuse+=front*weight;
        s.clear.diffuseTransmission=float4(back,weight);
    }
}

// Sample each input in its own coordinate set. Binding numbers here
// are relative to the first extension map (MaterialMap::Specular).
[noinline]
void readOptical(inout SurfaceLayer layer,MaterialExtras extra,float4 uv,float4 tx,float4 ty,
                 float3 n,float3 dx,float3 dy,uint slot) {
    uint mask=opticalMask(extra);
    if ((additionalMaterialFeatures&512u)!=0 && (mask&512u)!=0) {
        float weight=opticalFactor(extra,6).y;
        if (opticalAddress(extra,10)!=0) {
            uint bits=opticalSampler(extra,10);
            float4 texel=nativeChannel(extra,24,uv,tx,ty,bits,false);
            weight*=layerValue(texel,bits,texel.r);
        }
        layer.retroreflection=saturate(weight);
    }
    if ((mask&(126u|256u))==0) return;
    float4 surface=opticalFactor(extra,5);
    // A black thickness texel estimates zero distance for raster. It
    // must not change a volume to thin-wall scattering or prevent a ray
    // from reaching its actual exit face.
    layer.volume=surface.z>0;
    float4 sheen=opticalFactor(extra,2),film=opticalFactor(extra,3),diffuse=opticalFactor(extra,4);
    float2 direction=float2(1,0);
    float thickness=1;
    [loop] for (uint k=2;k<10;++k) {
        uint address=opticalAddress(extra,k);
        if (address==0) continue;
        uint bits=opticalSampler(extra,k);
        bool sheenMask=k==3 && layerChannel(bits)!=0;
        float4 texel=nativeChannel(extra,14+k,uv,tx,ty,bits,(k==3 && !sheenMask) || k==9);
        if (k==2) surface.z*=layerValue(texel,bits,texel.g);
        else if (k==3) sheen.rgb*=sheenMask ? float3(layerValue(texel,bits,texel.r)) : texel.rgb;
        else if (k==4) sheen.a*=layerValue(texel,bits,texel.a);
        else if (k==5) {
            // A standalone strength map has no direction vector in RG.
            float2 d=2*texel.rg-1;
            if (layerChannel(bits)==0 && dot(d,d)>1e-14) direction=normalize(d);
            surface.x*=layerValue(texel,bits,texel.b);
        } else if (k==6) film.a*=layerValue(texel,bits,texel.r);
        else if (k==7) thickness=layerValue(texel,bits,texel.g);
        else if (k==8) diffuse.a*=layerValue(texel,bits,texel.a);
        else diffuse.rgb*=texel.rgb;
    }
    surface.x=saturate(surface.x);
    surface.z=max(0,surface.z);
    film.a=saturate(film.a);
    thickness=saturate(thickness);
    layer.sheen=opticalFraction(sheen);
    if ((mask&256u)!=0) {
        layer.scatter=opticalFraction(diffuse);
        // Spline keys are validated on input. Bound only evaluation
        // overshoot so the phase density never reaches a singular pole.
        layer.scatterAnisotropy=clamp(opticalFactor(extra,6).x,-asfloat(0x3f7fffffu),asfloat(0x3f7fffffu));
    } else layer.diffuseTransmission=opticalFraction(diffuse);
    layer.boundary=slot;
    layer.absorption=opticalFactor(extra,1);
    layer.thickness=surface.z;
    layer.dispersion=surface.w;
    if (surface.z>0 && layer.diffuseTransmission.a>0) {
        float length=worldThickness(instances[slot].normal,n,surface.z);
        layer.diffuseTransmission.rgb*=volumeTransmittance(layer.absorption,length);
    }
    float depth=lerp(film.y,film.z,thickness);
    if (depth>0 && film.a>0)
        layer.iridescence=float4(film.x,depth,film.a,0);
    if (surface.x>0) {
        if ((additionalMaterialFeatures&(1u<<17))!=0) {
            uint address=extendedPrograms(extra);
            uint angle=address!=0 ? nativeDirectory[address].x : 0;
            if (angle!=0) {
                uint4 controls=nativeDirectory[angle+1+nativeDirectory[angle].x];
                float4 value=expressionSample(extra,angle,0,uv,tx,ty,false,false,false,0);
                float turns=scalarComponent(value,controls.x)*asfloat(controls.z)+asfloat(controls.y);
                surface.y+=turns*asfloat(controls.w)*6.28318530718;
            }
        }
        float c=cos(surface.y),s=sin(surface.y);
        float2 rotated=float2(c*direction.x-s*direction.y,s*direction.x+c*direction.y);
        // mappedNormal accepts the renderer's inverted green channel.
        // This direction is in glTF tangent space, like a normal image.
        // In the absence of vertex tangents the base normal UVs define
        // the frame. The direction map keeps its own sampling domain.
        uint bits=nativeMap(extra,2)!=0 ? extra.sampling.z : opticalSampler(extra,5);
        float3 t=mappedNormal(n,dx,dy,textureDx(tx,extra,bits),textureDy(ty,extra,bits),
                              0.5+0.5*float2(rotated.x,-rotated.y),extra.inputs.tangent);
        t-=n*dot(t,n);
        if (dot(t,t)<1e-12) {
            float3 axis=tangentAxis(n);
            t=axis*rotated.x+cross(n,axis)*rotated.y;
        }
        layer.anisotropy=float4(normalize(t),surface.x);
    }
}

[noinline]
SurfaceLayer readInterface(float4 uv, float4 tx, float4 ty, MaterialExtras extra,
                           float3 normal, float3 dx, float3 dy, float3 face, float3 view,uint slot,
                           SubstrateSamples samples) {
    SurfaceLayer layer = (SurfaceLayer)0;
    if ((materialFeatures & 4u) == 0) return layer;
    MaterialFilm film = materialFilm(uv,tx,ty,extra,samples);
    layer.ior = film.ior;
    layer.transmission = saturate(film.transmission);
    layer.throughTint = film.throughTint;
    if ((materialLayoutFeatures&(126u<<23))!=0 || (additionalMaterialFeatures&512u)!=0)
        readOptical(layer,extra,uv,tx,ty,normal,dx,dy,slot);
    if ((materialFeatures&8u)==0) return layer;
    layer.amount = saturate(film.coat);
    if (layer.amount > 0) {
        layer.rough = clamp(film.roughness,0.08,1.0);
        float3 n = film.hasNormal ? mappedNormal(normal,dx,dy,textureDx(tx,extra,film.normalFlags),
            textureDy(ty,extra,film.normalFlags),film.normal,extra.inputs.tangent) : normal;
        layer.normal = validShadingNormal(n,face,view);
    }
    return layer;
}

// Separate the transmission program from ordinary panes, decals and
// alpha. Its three color draws share the same shader specialization.
[vk::constant_id(2709)]
const uint transmissionPass = 0;

float3 transmittedColor(SurfaceLayer layer, float3 n, float3 v, float3 base, float metal, float4 reflectance) {
    float3 f0 = reflectance.a>0 ? transportFraction(reflectance.rgb) : float3(interfaceF0(layer.ior > 0 ? layer.ior : 1.5));
    float3 throughput=transmittedFraction(saturate(dot(n,v)),f0,reflectance,
                                           layer.iridescence.xyz,layer.sheen,base,layer.throughTint);
    float direct=layer.volume ? 1 : 1-layer.scatter.a;
    return (1-metal)*layer.transmission*direct*throughput*(1-clearWeight(layer,v));
}

// Dispersion requires a distinct refracted sampling site for each band.
// The single-source blend path also selects one destination factor at a time.
uint transmissionBand() {
#if defined(COSMIC_GROUPED_GATHER) || defined(COSMIC_REFERENCE)
    return 1;
#else
    return object.transmissionChannel & 3u;
#endif
}

uint rasterTopology() {
#if defined(COSMIC_GROUPED_GATHER) || defined(COSMIC_REFERENCE)
    return 0;
#else
    return object.transmissionChannel>>2;
#endif
}

float opticalIndex(float ior,float dispersion,uint band) {
    if (dispersion<=0 || band==1) return ior;
    float shift=(ior-1)*.025*dispersion;
    return clamp(ior+(band==0 ? -shift : shift),1,1e20);
}

// A raster pass uses the authored thickness map as its estimate of
// the exit point. Absorption distances are always measured in world units.
float3 slabOffset(SurfaceLayer layer,float3 n,float3 v,uint band) {
    float eta=opticalIndex(layer.ior,layer.dispersion,band);
    float3 entering=refract(-v,n,rcp(eta));
    float distance=worldThickness(instances[layer.boundary].normal,entering,layer.thickness);
    return entering*distance;
}

// A transmitting surface only uses fractional opacity for BLEND. MASK
// selects fragments separately and opaque glass can have zero base alpha.
float transmissionOpacity(float4 material, float alpha) {
    return material.z > 0 ? saturate(alpha) : 1;
}

// Both source colors refer to the same attachment. Alpha already contains
// the scene depth and is never enabled in the color write mask.
struct DualTransmission {
    [[vk::location(0), vk::index(0)]] float4 reflection : SV_Target0;
    [[vk::location(0), vk::index(1)]] float4 destination : SV_Target1;
};

float4 transmissionBlend(float4 material, float4 base, float3 reflection, float3 through, out float3 factors) {
    uint channel=transmissionBand();
    float opacity = transmissionOpacity(material,base.a);
    factors = lerp(1,through,opacity);
    float destination = lerp(1,through[channel],opacity);
    return float4(opacity*reflection,destination);
}

// Folding a visible GGX reflection about the tangent plane centers the
// transmission distribution on the incoming ray. A smooth, infinitesimal
// sheet has no macroscopic deflection. The residual Smith masking is
// G1(L) after dividing the separable BTDF by its VNDF sampling density.
float transmissionRoughness(float rough,float ior) {
    // Wavefront Ni may be less than one. Swapping the two media of a
    // thin interface must preserve the blur and its normal reflectance.
    float ratio=ior>0 && ior<1 ? rcp(ior) : ior;
    return rough <= 0.08 ? 0 : rough*saturate(2*(ratio-1));
}

float transmissionDirection(float3 n,float3 v,float3 face,float rough,float2 uv,out float3 direction) {
    direction = -v;
    if (rough <= 0) return 1;
    SurfaceBRDF b = (SurfaceBRDF)0;
    b.n=n;
    b.v=v;
    b.nv=max(0.0001,saturate(dot(n,v)));
    b.alphaSquared=rough*rough*rough*rough;
    float3 l=visibleReflection(b,uv);
    float nl=dot(n,l);
    direction=reflect(l,n);
    if (nl<=0 || dot(face,direction)>=0) return 0;
    return 2*nl/(nl+sqrt(nl*nl*(1-b.alphaSquared)+b.alphaSquared));
}

[[vk::binding(4, 1)]] Texture2D<float4> transmissionBackdrop;

// Trace the same visible-normal distribution as the reference against
// the resolved backdrop. Alpha holds axial scene depth. A sheet touching
// its target stays sharp, even as the distribution broadens with distance.
[noinline]
float3 transmittedBackdrop(float3 p,float3 n,float3 v,float3 face,float rough,float2 pixel,float3 displacement) {
    uint width,height;
    transmissionBackdrop.GetDimensions(width,height);
    float2 size=float2(width,height);
    float4 center=transmissionBackdrop.Load(int3(int2(pixel),0));
    float depth=cameraDepth(p);
    float gap=max(0,center.a-depth-dot(displacement,cameraForward()));
    float3 radiance=0;
    float rotation=frac(dot(floor(pixel),float2(.754877666,.569840296)));
    uint count=rough>0 ? 12u : 1u;
    [loop] for (uint i=0;i<count;++i) {
        float2 uv=float2((float(i)+.5)/float(count),frac(rotation+float(i)*.618033989));
        float3 direction;
        float weight=transmissionDirection(n,v,face,rough,uv,direction);
        if (weight<=0) continue;
        float axial=dot(direction,cameraForward());
        float3 color=center.rgb;
        if (axial>0.0001 && (gap>0 || any(displacement!=0))) {
            float3 target=p+displacement+direction*(gap/axial);
            float4 clip=mul(object.viewProjection,float4(target,1));
            float2 screen=(clip.xy/clip.w*.5+.5)*size;
            int2 at=int2(clamp(screen,0,size-1));
            float4 tap=transmissionBackdrop.Load(int3(at,0));
            // A foreground silhouette cannot contribute through a pane
            // behind it. Keep the unoccluded center for hidden samples.
            if (tap.a>=depth) color=tap.rgb;
        }
        radiance+=weight*color;
    }
    return radiance/float(count);
}

float4 transmissionOverlay(float4 material,float4 base,float3 reflection,float3 through,float rough,
                           float3 p,float3 n,float3 v,float3 face,float2 pixel,SurfaceLayer layer,out float3 factors) {
    float3 displacement=0;
    if (layer.thickness>0) {
        float3 offset=slabOffset(layer,n,v,transmissionBand());
        through*=volumeTransmittance(layer.absorption,length(offset));
        if (layer.ior!=1) displacement=offset;
    }
    // Keep hardware blending at smooth interfaces to preserve coverage
    // for coincident projected triangles and multisample edges.
    if ((rough>0 || any(displacement!=0)) && any(through>0)) {
        reflection+=through*transmittedBackdrop(p,n,v,face,rough,pixel,displacement);
        through=0;
    }
    return transmissionBlend(material,base,cameraColor(reflection),through,factors);
}

[shader("fragment")]
float4 skyPS(float2 uv : TEXCOORD0) : SV_Target {
    return skyRadiance(uv, abs(float2(ddx(uv.x),ddy(uv.y))), object.viewProjection, object.eyeTime.xyz);
}

float3 sunVisibility(float3 p, float3 face, float rotation) {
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
    bool potential;
    return weatherTransmission(p) * sourceColor(rayStart(p,face), solarAxis(), sourceSine(), rayReach(), rotation, count,potential);
#else
    return weatherTransmission(p) * visibility(p, face);
#endif
}

// UnlitTexture::BaseColor in Assets/Material.hpp. Keep the existing lamp
// and lit blend routes when the material has no texture-mode flag.

// A glTF blend stores straight opacity. Legacy decals store transmittance
// and a separate upper bound on the overlay opacity.
float overlayCoverage(float4 material, float alpha) {
    return material.y == 7 || material.y == 8 ? saturate(alpha) : saturate(material.z * (1-alpha));
}

// The same sky and bounce estimate applies to a primary surface and
// to the material seen through a specular pane, including thin sheets.
[noinline]
float3 environmentLight(SurfaceBRDF s, float3 p, float3 geometric, float rough,
                        float diffuseVisibility, float3 sunlight) {
    float3 r = reflect(-s.v,s.n);
    float4 table = ggxResponse(s.nv,rough);
    float3 mirror = singleAlbedo(s.f0,table.xy,s.edgeLoss);
    float3 front = broadAlbedo(s,table), back = 0;
    if (thinSheet(s)) {
        SheetAlbedo a = sheetAlbedo(s,rough,false);
        front = a.front;
        back = a.back;
        mirror = a.single;
    }
    // Along the broad axis more of the environment is visible. Bend
    // toward a cylindrical reflection and use its equivalent lobe area.
    float skyRoughness=rough;
    if (anisotropic(s)) {
        float3 t=s.clear.anisotropy.xyz;
        float3 axis=s.v-t*dot(t,s.v);
        float2 widths=slopeWidths(s);
        if (dot(axis,axis)>1e-10) {
            float3 bent=normalize(lerp(s.n,normalize(axis),widths.x-widths.y));
            r=reflect(-s.v,bent);
        }
        skyRoughness=sqrt(sqrt(widths.x*widths.y));
    }
    // Rotating the bent reflection through pi maps the anisotropic
    // approximation into the same tangent frame as the retro BRDF.
    // Keep each direction's visibility separate until after shading.
    float w = retroWeight(s);
    float3 returnMirror = mirror*w;
    float3 returnSky = 0;
    [branch] if (w > 0) {
        float3 axis = anisotropic(s) ? reflect(-r,s.n) : s.v;
        returnSky = skyLookup(axis,skyRoughness)*returnMirror;
        mirror *= 1-w;
    }
    float3 specular = skyLookup(r,skyRoughness) * mirror;
    float3 diffuse = front * diffuseSky(s.n) * diffuseVisibility;
    if (thinSheet(s)) {
        diffuse += back * diffuseSky(-s.n);
    } else if (s.wet > 0) {
        float3 waterSky = skyLookup(reflect(-s.v,s.coat),grid[0].film.z);
        float3 film = filmDiffuse(s);
        float fresnel = filmResponse(dot(s.v,s.coat)).a;
        specular = lerp(specular,waterSky*fresnel,s.wet);
        diffuse = lerp(diffuse,film*diffuseSky(s.coat)*diffuseVisibility,s.wet);
        mirror = lerp(mirror,float3(fresnel),s.wet);
        returnSky *= 1-s.wet;
        returnMirror *= 1-s.wet;
        front = lerp(front,film,s.wet);
    }
    if (s.clear.amount > 0) {
        float weight = clearWeight(s.clear,s.v);
        float energy = clearAlbedo(s);
        float3 coatSky = skyLookup(reflect(-s.v,s.clear.normal),s.clear.rough);
        specular = lerp(specular,coatSky*energy,weight);
        mirror = lerp(mirror,float3(energy),weight);
        returnSky *= 1-weight;
        returnMirror *= 1-weight;
        diffuse *= 1-weight;
        front *= 1-weight;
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
    [branch] if (w > 0) {
        float3 retroLobe = lerp(1.5*s.v,s.n,rough*rough);
        float3 visibility = lerp(light.visibility(s.v),light.visibility(s.n),rough*rough);
        ambient += returnSky*visibility;
        reflection += returnMirror*light.bounce(retroLobe);
        lamps += returnMirror*light.lamps(retroLobe);
    }
    return ambient*grid[0].photometry.y + (reflection*sunlight*weatherTransmission(p) + lamps)/pi;
#else
    return (diffuse + specular + returnSky) * grid[0].photometry.y;
#endif
}

[noinline]
float4 shadeSurface(float3 p, float3 geometric, float3 n, float4 base,
                    float roughness, float metal, float kind, float depth,
                    float diffuseVisibility = 1.0, bool directOnly = false, float2 pixel = float2(0),
                    bool lampsOnly = false, float wet = 0, float ambientVisibility = 1,
                    float4 reflectance = float4(0), SurfaceLayer clear = (SurfaceLayer)0) {
    if (kind == 5) return float4(base.rgb,depth);
    if (kind == 2) return float4(0,0,0,depth); // self-emission is applied after lighting
    bool glass = kind == 1;
    float rough = glass ? 0.12 : clamp(roughness, 0.08, 1.0);
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.n = glass ? geometric : n;
    s.v = towardCamera(object.eyeTime.xyz,p);
    s.nv = max(saturate(dot(s.n,s.v)), 0.0001);
    s.f0 = glass ? float3(0.04) : materialF0(base.rgb,metal,reflectance);
    s.diffuse = glass ? float3(0) : base.rgb * (1-metal);
    s.alphaSquared = rough * rough * rough * rough;
    configureLayers(s,geometric,kind,metal,wet);
    float slab=0;
    if (clear.thickness>0 && clear.scatter.a>0 && clear.transmission>0)
        slab=length(slabOffset(clear,n,s.v,transmissionBand()));
    applyInterface(s,clear,base.rgb,metal,reflectance,slab);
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
        direct += evaluateDirect(s,solarAxis(),sourceCap()) * sunlight * sunVisibility(p,side,rotation.x) * pathBeam(p,solarAxis(),rayReach());
    }
    if (directOnly) return float4(exposed(direct), depth);

    float3 indirect = environmentLight(s,p,geometric,rough,diffuseVisibility,sunlight);
    return float4(exposed(direct + indirect*ambientVisibility), depth);
}

float3 faceCamera(float3 normal, float3 p) {
    float3 n = normalize(normal);
    return dot(n,towardCamera(object.eyeTime.xyz,p)) < 0 ? -n : n;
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
                 sunVisibility(p,side,sampleRotation(pixel)) * pathBeam(p,solarAxis(),rayReach());
    }
    value += hit.lighting.rgb + hit.lighting.a * environmentLight(b,p,hit.face,hit.rough,1,solarTint()*grid[0].photometry.x);
    return pathResult(path,value,rng);
}

float3 directReflection(float3 origin, float3 direction, float2 pixel) {
    SampleSequence rng = sequenceAt(uint2(pixel),camera.phase,8213);
    float3 result = 0;
    uint route = 0;
    [loop] for (uint branch=0; branch<paneRouteCount; ++branch) {
        uint next;
        RadiancePath path = followPanes(origin,direction,rng,true,route,next);
        result += directReceiver(path,pixel,rng);
        route = next;
        if (route == 0) break;
    }
    return result;
}
#endif

// Use the original triangle plane, including nonuniform scales and
// mirrored transforms. Importer split normals are for smooth shading.
float3 paneFace(Varyings input) {
    float3 n = cross(ddx(input.world),ddy(input.world));
    return faceCamera(dot(n,n) > 1e-24 ? n : input.normal,input.world);
}

float4 standardFragment(uint id,Varyings input,bool front,out float3 factors) {
    factors=1;
    float4 material = materials[object.materialIndex];
    uint mode=rasterTopology();
    if (mode<3 && transmissionPass==0 && material.y == 1) {
        float3 n = paneFace(input);
        float3 incident = -towardCamera(object.eyeTime.xyz,input.world);
        float2 rt = paneResponse(material,dot(incident,n));
        float3 direction = reflect(incident,n);
#ifdef COSMIC_PANE_DIRECT
        float3 mirror = directReflection(rayStart(input.world,n),direction,input.clip.xy);
#else
        float3 mirror = visibleSky(direction)*grid[0].photometry.y + diskRadiance(input.world,direction);
#endif
        return paneBlend(rt,exposed(mirror));
    }
    float3 uv = float3(input.uv.xy, material.x);
    MaterialExtras extra = materialExtras(object.materialIndex);
    extra.inputs=rasterInputs(input.additional,input.tangent,object.materialIndex);
    if (mode==0 && !visibleFace(object.materialIndex,front,instances[id])) discard;
    float4 tx = ddx(input.uv), ty = ddy(input.uv);
    float4 base = materialBase(material.x,input.uv,tx,ty,extra) * input.tint;
    base.a*=angularOpacity(extra,input.normal,towardCamera(object.eyeTime.xyz,input.world));
    bool visible=coveredSample(material,input.uv,input.tint.a,extra,base.a);
    if (mode>=3) {
        if (!visible) discard;
        float3 rgb=base.rgb;
        if (!usesUnlitColor(material)) rgb+=sampledLighting(input.uv,tx,ty,extra).rgb;
        float coverage=material.y==7 || material.y==3 ? overlayCoverage(material,base.a) : cameraDepth(input.world);
        factors=coverage;
        return float4(cameraColor(rgb),coverage);
    }
    if (transmissionPass==0 && usesUnlitColor(material)) {
        if (!visible) discard;
        return float4(cameraColor(base.rgb),material.y == 7 ? overlayCoverage(material,base.a) : cameraDepth(input.world));
    }
    // Keep every quad derivative above per-sample exits. The remaining
    // texture lookups all take explicit gradients or mip levels.
    float3 shadingDx=ddx(input.normal), shadingDy=ddy(input.normal);
    float3 normalDx=mode==0 ? ddx(input.world) : 0;
    float3 normalDy=mode==0 ? ddy(input.world) : 0;
    if (!visible) discard;
    bool blended=material.y==3 || material.y==7;
    float alpha=blended ? overlayCoverage(material,base.a) : cameraDepth(input.world);
    if (transmissionPass!=0) {
        if (transmissionOpacity(material,base.a)==0) return float4(0,0,0,1);
    } else if (blended && alpha==0) return 0;
    float4 lighting = sampledLighting(input.uv,tx,ty,extra);
    if (material.y == 5)
        base.rgb = front ? visibleEmitter(emitterCode(id,object.materialIndex),base.rgb) : 0;
    float4 reflectance;
    SubstrateSamples samples;
    float4 packed = materialSurface(material.x,input.uv,tx,ty,extra,reflectance,samples);
    float authoredRoughness=packed.z;
    packed.z = filteredRoughness(packed.z,input.normal,shadingDx,shadingDy);
    float3 geometric = faceCamera(input.normal, input.world);
    float3 n = mappedNormal(geometric, normalDx, normalDy,
                            textureDx(tx,extra,extra.sampling.z),textureDy(ty,extra,extra.sampling.z),packed.xy,input.tangent);
    float3 plane = cross(normalDx,normalDy);
    float3 face = dot(plane,plane) > 1e-24 ? faceCamera(plane, input.world) : geometric;
    n = validShadingNormal(n,face,towardCamera(object.eyeTime.xyz,input.world));
    float3 view = towardCamera(object.eyeTime.xyz,input.world);
    SurfaceLayer clear = readInterface(input.uv,tx,ty,extra,geometric,normalDx,normalDy,face,view,id,samples);
    if (clear.amount > 0)
        clear.rough = filteredRoughness(clear.rough,input.normal,shadingDx,shadingDy);
    float layer = layerWeight(material,input.world,face,packed.w);
    float4 lit = shadeSurface(input.world, layer > 0 || sheetKind(material.y) || opticalSheet(clear) || clear.scatter.a>0 ? face : geometric, n,
                        base,packed.z,metalContent(material.y,packed.w),material.y,alpha,1,false,input.clip.xy,false,layer,lighting.a,reflectance,clear);
    lit.rgb = cameraColor(lit.rgb + exposed(lighting.rgb*grid[0].photometry.w*(1-clearWeight(clear,view))));
    if (transmissionPass!=0) return transmissionOverlay(material,base,lit.rgb,
        transmittedColor(clear,n,view,base.rgb,packed.w,reflectance),transmissionRoughness(authoredRoughness,clear.ior),
        input.world,n,view,face,input.clip.xy,clear,factors);
    return lit;
}

[shader("fragment")]
float4 standardPS(nointerpolation uint id : TEXCOORD11, Varyings input, bool front : SV_IsFrontFace) : SV_Target {
    float3 unused;
    return standardFragment(id,input,front,unused);
}

[shader("fragment")]
DualTransmission dualTransmissionPS(nointerpolation uint id : TEXCOORD11, Varyings input, bool front : SV_IsFrontFace) {
    float3 factors;
    float4 color=standardFragment(id,input,front,factors);
    DualTransmission result={color,float4(factors,1)};
    return result;
}
