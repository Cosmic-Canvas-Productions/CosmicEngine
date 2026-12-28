#pragma once
#include "InstanceData.slang"
[[vk::binding(0, 0)]] Sampler2DArray<float4> paint;
[[vk::binding(1, 0)]] Sampler2DArray<float4> surfaceMap;
// The ordinary path aliases paint. Block-compressed materials bind the
// original alpha plane of each pinned layer so silhouettes stay exact.
[[vk::binding(10, 0)]] Sampler2DArray<float4> opacityMap;
[[vk::binding(1, 1)]] StructuredBuffer<float4> materials;
[[vk::binding(15, 0)]] StructuredBuffer<uint4> vertexColors;
[[vk::binding(18, 0)]] StructuredBuffer<uint4> nativeDirectory;

// Each immutable geometry binding knows which paths it can exercise.
// The general default remains available for custom scene providers.
#ifdef COSMIC_RESIDENT_MATERIALS
// Texture arrays have no extended material records. Eliminate their
// sampling and optical branches before driver specialization. Geometry
// can still supply colors, tangents and an opacity cutoff.
[vk::constant_id(2708)]
const uint materialAttributes = 194u;
static const uint materialFeatures = 0u;
static const uint additionalMaterialFeatures = 0u;
#else
[vk::constant_id(2708)]
const uint materialFeatures = 195;
#ifdef COSMIC_BASE_MAP_MATERIALS
static const uint additionalMaterialFeatures = 0u;
#else
[vk::constant_id(2712)]
const uint additionalMaterialFeatures = 0u;
#endif
#define materialAttributes materialFeatures
#endif

// Keep native maps, layer adjustments, clearcoat, transmission and the
// two primary UV sets. The host checks both feature words before using
// this module. Only extra UVs, transforms, wide samples and the optical
// extensions consult this subset of the 2708 flags.
#ifdef COSMIC_BASE_MAP_MATERIALS
static const uint materialLayoutFeatures = 0u;
#else
#define materialLayoutFeatures materialFeatures
#endif

// Four 32-vertex page addresses per row, allocated only where a tint
// exists. This also keeps ray traversal independent of the mesh count.
float4 vertexTint(uint index) {
    if ((materialAttributes & 2u) == 0) return float4(1);
    if (index/128 >= vertexColors[0].x) return float4(1);
    uint address = vertexColors[1+index/128][(index/32)%4];
    if (address == 0) return float4(1);
    return asfloat(vertexColors[address+index%32]);
}

float4 vertexTint(uint a, uint b, uint c, float3 weights) {
    if ((materialAttributes & 2u) == 0) return float4(1);
    if (vertexColors[0].x == 0) return float4(1);
    return vertexTint(a)*weights.x + vertexTint(b)*weights.y + vertexTint(c)*weights.z;
}

// Bindings beyond TEXCOORD_1 are sparse. A missing stream contributes
// zero coordinates, including material assignments on a different mesh.
struct ExtraUV {
    float4 values[13];
};
// Ray hits and visibility-buffer resolves reconstruct from triangle
// indices and weights. Pass those coordinates through the lighting call
// chain and fetch sparse UVs only when sampled. This avoids three private
// 13-vector arrays per material.
// The base-map shaders retain the full RasterUV interface. The host
// excludes bindings outside the primary sets, so no sparse data is needed.
#if defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_CAPTURE_CARDS) || defined(COSMIC_REFERENCE) || \
    defined(COSMIC_BASE_GATHER) || defined(COSMIC_FILM_GATHER) || defined(COSMIC_BASE_MAP_MATERIALS)
#define COSMIC_HIT_UVS 1
#endif
// Long transport paths benefit from carrying the triangle just once.
// Visibility resolves repeatedly consume all three operands. Keeping
// them ready there avoids spilling the reconstructed sample records.
#if defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_BASE_MAP_MATERIALS)
#define COSMIC_COMPACT_TRIANGLE 1
#endif
#ifdef COSMIC_HIT_UVS
struct SampleUV {
    uint3 corners;
    float2 weights;
    bool valid;
};
#else
typedef ExtraUV SampleUV;
#endif
struct SurfaceInputs {
#ifndef COSMIC_COMPACT_TRIANGLE
    SampleUV uv, tx, ty;
#elif !defined(COSMIC_BASE_MAP_MATERIALS)
    bool valid;
#endif
    float4 tangent;
    float footprint;
#ifndef COSMIC_BASE_MAP_MATERIALS
    // Layered texture operands can pull any stream on this triangle.
    uint3 corners;
    float2 bary,baryX,baryY;
#endif
};

float4 vertexTangent(uint index,float4x4 world) {
    if ((materialAttributes&16u)==0) return 0;
    uint4 header=vertexColors[0];
    if (header.y==0 || index>=header.w) return 0;
    uint address=vertexColors[header.y+index/128][(index/32)%4];
    if (address==0) return 0;
    float4 source=asfloat(vertexColors[address+index%32]);
    float3 t=mul((float3x3)world,source.xyz);
    float len=dot(t,t);
    if (!(len>1e-20 && isfinite(len))) {
        float scale=max(abs(t.x),max(abs(t.y),abs(t.z)));
        if (!(scale>0 && isfinite(scale))) return 0;
        t/=scale;
        len=dot(t,t);
    }
    bool mirror=reflectedFrame(world[0].xyz,world[1].xyz,world[2].xyz);
    return float4(t*rsqrt(len),source.w*(mirror ? -1 : 1));
}
float4 triangleTangent(uint3 i,float3 w,float4x4 world) {
    if ((materialAttributes&16u)==0) return 0;
    return vertexTangent(i.x,world)*w.x+vertexTangent(i.y,world)*w.y+vertexTangent(i.z,world)*w.z;
}

// SceneBuffers splits the one-based source between two exact integer
// components. Resolve it identically for UV bindings and texture samples.
uint materialSource(uint4 sampling) {
    return (sampling.x>>9)|((sampling.z>>22)<<15);
}

// Resolve the selected finish before interpolation. A page may contain
// many raw UV sets used by mutually exclusive alternatives. The varying
// count depends only on the active material's inputs.
uint2 uvBindings(uint materialIndex) {
    if ((materialLayoutFeatures&(1u<<30))==0) return 0;
    uint count,stride;
    materials.GetDimensions(count,stride);
    uint2 directory=uint2(materials[count-1].xy);
    uint size=directory.x|(directory.y<<16);
    if (size==0u) return 0;
    uint source=materialSource(uint4(materials[2*size+materialIndex]));
    if (source==0u) return 0;
    uint first=(source-1)*27u;
    return uint2(nativeDirectory[first+16].w,(nativeDirectory[first+3].z>>8)&31u);
}
uint2 vertexUVRange(uint index) {
    if ((materialLayoutFeatures&32u)==0) return 0;
    uint4 header=vertexColors[0];
    if (header.z==0 || index>=header.w) return 0;
    uint address=vertexColors[header.z+index/4][index%4];
    uint pairs=address&15u,first=address>>4;
    if (pairs==15u) {
        uint4 range=vertexColors[first];
        pairs=range.z;
        first=range.x+(index-range.y)*pairs;
    }
    return uint2(first,pairs);
}
float2 vertexUV(uint index,uint source) {
    uint2 range=vertexUVRange(index);
    if (source<2 || source-2>=2*range.y) return 0;
    float4 pair=asfloat(vertexColors[range.x+(source-2)/2]);
    return (source&1u)!=0 ? pair.zw : pair.xy;
}
ExtraUV gatherUVs(uint index,uint2 bindings) {
    ExtraUV extra=(ExtraUV)0;
    uint2 range=vertexUVRange(index);
    uint first=range.x,pairs=range.y;
    if (pairs==0) return extra;
    if ((materialLayoutFeatures&(1u<<30))!=0 && bindings.y!=0) {
        [loop] for (uint slot=0;slot<bindings.y;++slot) {
            uint source=nativeDirectory[bindings.x+2*slot].x;
            if (source<2 || source-2>=2*pairs) continue;
            float4 pair=asfloat(vertexColors[first+(source-2)/2]);
            float2 uv=(source&1u)!=0 ? pair.zw : pair.xy;
            if ((slot&1u)!=0) extra.values[slot/2].zw=uv;
            else extra.values[slot/2].xy=uv;
        }
    } else {
        [unroll] for (uint j=0;j<12;++j)
            if (j<pairs) extra.values[j]=asfloat(vertexColors[first+j]);
    }
    return extra;
}
ExtraUV vertexUVs(uint index,uint materialIndex) {
    if ((materialLayoutFeatures&32u)==0) return (ExtraUV)0;
    return gatherUVs(index,uvBindings(materialIndex));
}

#ifdef COSMIC_HIT_UVS
[noinline]
float2 hitUV(SampleUV sample,uint source,float scale,bool gradient) {
    if (!sample.valid || source<2 || (materialLayoutFeatures&32u)==0) return 0;
    float2 a=vertexUV(sample.corners.x,source);
    float2 u=vertexUV(sample.corners.y,source)-a;
    float2 v=vertexUV(sample.corners.z,source)-a;
    if (gradient) return scale*(u*sample.weights.x+v*sample.weights.y);
    return a+u*sample.weights.x+v*sample.weights.y;
}
#endif

SurfaceInputs triangleInputs(uint3 indices,float3 w,float2 dx,float2 dy,uint materialIndex) {
    SurfaceInputs inputs=(SurfaceInputs)0;
    inputs.footprint=1;
#ifndef COSMIC_BASE_MAP_MATERIALS
    if ((materialLayoutFeatures&32u)==0) return inputs;
    inputs.corners=indices;
    inputs.bary=w.yz;
    inputs.baryX=dx;
    inputs.baryY=dy;
#ifdef COSMIC_COMPACT_TRIANGLE
    inputs.valid=true;
#elif defined(COSMIC_HIT_UVS)
    SampleUV uv={indices,w.yz,true}, tx={indices,dx,true}, ty={indices,dy,true};
    inputs.uv=uv;
    inputs.tx=tx;
    inputs.ty=ty;
#else
    uint2 bindings=uvBindings(materialIndex);
    ExtraUV a=gatherUVs(indices.x,bindings), b=gatherUVs(indices.y,bindings), c=gatherUVs(indices.z,bindings);
    [unroll] for (uint j=0;j<13;++j) {
        float4 u=b.values[j]-a.values[j], v=c.values[j]-a.values[j];
        inputs.uv.values[j]=a.values[j]+u*w.y+v*w.z;
        inputs.tx.values[j]=u*dx.x+v*dx.y;
        inputs.ty.values[j]=u*dy.x+v*dy.y;
    }
#endif
#endif
    return inputs;
}

// The heaviest fixed-function path carries previous positions as well
// as normals, tangents, HDR tint and UV0/1. Six more float4s plus one
// flat address fit on devices with 64 inter-stage components. For bigger
// layouts, use the rasterizer's own perspective-correct corner weights.
[vk::constant_id(2711)]
const uint pullRasterUVs=0;

struct RasterUV {
    float4 values[6];
    nointerpolation uint3 corners;
};

RasterUV directUVs(uint index,uint materialIndex) {
    RasterUV result=(RasterUV)0;
    ExtraUV extra=vertexUVs(index,materialIndex);
    [unroll] for (uint j=0;j<6;++j) result.values[j]=extra.values[j];
    return result;
}

[[vk::binding(5,1)]] ByteAddressBuffer rasterVertices;
[[vk::binding(6,1)]] StructuredBuffer<uint> rasterIndices;
struct RasterVertex {
    uint index;
    float3 position,normal;
    float4 uv;
    RasterUV additional;
};

RasterVertex pullVertex(uint corner) {
    RasterVertex v=(RasterVertex)0;
    uint count,stride;
    rasterIndices.GetDimensions(count,stride);
    v.index=rasterIndices[corner];
    uint offset=40u*v.index;
    v.position=asfloat(rasterVertices.Load3(offset));
    v.normal=asfloat(rasterVertices.Load3(offset+12));
    v.uv=asfloat(rasterVertices.Load4(offset+24));
    // List topologies use the first vertex as the provoking vertex.
    // Cycling by absolute index handles arbitrary submesh starts. Clamp
    // speculative reads of the non-provoking vertices at the stream end.
    uint lane=corner%3u;
    v.additional.values[0][lane]=1;
    v.additional.corners[lane]=v.index;
    v.additional.corners[(lane+1)%3u]=rasterIndices[min(corner+1,count-1)];
    v.additional.corners[(lane+2)%3u]=rasterIndices[min(corner+2,count-1)];
    return v;
}

SurfaceInputs rasterInputs(RasterUV uv,float4 tangent,uint materialIndex) {
    SurfaceInputs inputs=(SurfaceInputs)0;
    if ((materialLayoutFeatures&32u)!=0) {
        if (pullRasterUVs!=0) {
            float3 weights=uv.values[0].xyz;
            inputs=triangleInputs(uv.corners,weights,ddx(weights.yz),ddy(weights.yz),materialIndex);
        }
#ifndef COSMIC_HIT_UVS
        else {
            [unroll] for (uint j=0;j<6;++j) {
                inputs.uv.values[j]=uv.values[j];
                inputs.tx.values[j]=ddx(uv.values[j]);
                inputs.ty.values[j]=ddy(uv.values[j]);
            }
        }
#endif
    }
    inputs.tangent=tangent;
    inputs.footprint=1;
    return inputs;
}

// Slang keeps these shared functions out of line until Vulkan can
// specialize samplers and traversal for the current geometry.
// The first array retains its historical layout. A nonzero directory
// entry in the final vector gives the stride of the two extra arrays.
struct MaterialExtras {
    float4 lighting; // linear emission, one-based optional texture index
    uint4 sampling;  // color, surface + specular index, normal, packed emission + occlusion
    uint first,flags; // native directory offset and material flags
    uint pose; // optional numeric rows for this draw and frame
    SurfaceInputs inputs;
};

// Above-white diffuse gain is legal, but Fresnel coefficients, filter
// transmittance and feedback in an irradiance volume are fractions.
// Preserve chromaticity when converting an HDR color to a fraction.
float3 transportFraction(float3 color) {
    return max(0,color)/max(1,max(color.r,max(color.g,color.b)));
}
float3 materialF0(float3 base, float metal, float4 authored) {
    if (authored.a>0) return transportFraction(authored.rgb);
    float3 dielectric=authored.a<0 ? transportFraction(authored.rgb) : float3(0.04);
    return lerp(dielectric,transportFraction(base),metal);
}

[noinline]
MaterialExtras materialExtras(uint index) {
    if ((materialFeatures & 1u) == 0) return (MaterialExtras)0;
    uint count, stride;
    materials.GetDimensions(count, stride);
    uint2 directory = uint2(materials[count-1].xy);
    uint size = directory.x | (directory.y << 16);
    MaterialExtras extra = (MaterialExtras)0;
    if (size != 0) {
        extra.lighting = materials[size+index];
        extra.sampling = uint4(materials[2*size+index]);
        uint source=materialSource(extra.sampling);
        extra.sampling.x=(extra.sampling.x&511u)|(((extra.sampling.z>>16)&7u)<<9);
        uint surface=extra.sampling.y;
        extra.sampling.y=(surface&511u)|((extra.sampling.z&28672u)>>3)|((surface>>9)<<12);
        // The 24-bit sampler pair in W is full. Recover the optional
        // occlusion selector from Z before discarding its upper bits.
        extra.sampling.w|=((extra.sampling.z>>19)&7u)<<25;
        extra.sampling.z&=4095u;
        if ((materialFeatures&4u)!=0 && source!=0) {
            extra.first=(source-1)*27u;
            uint2 motion=uint2(materials[count-1].zw);
            if (index>=size-motion.x)
                extra.pose=3*size+(index-(size-motion.x))*motion.y;
            extra.flags=nativeDirectory[extra.first+3].z;
            if (extra.flags!=0 && nativeDirectory[extra.first].z==0 &&
                nativeDirectory[extra.first+3].x!=0)
                extra.sampling.z=nativeDirectory[extra.first+12].x;
        }
    }
    return extra;
}

// Preserve the same scale then rotation then translation order as
// the baked vertex path. A derivative is a vector, so it gets only the
// linear part. The ray footprint is applied in the selected source set.
float2 placeTextureUV(float2 v,uint4 info,float4 basis,bool gradient) {
    if (info.w!=0) {
        float2 transformed=float2(dot(basis.xy,v),dot(basis.zw,v));
        return gradient ? transformed : transformed+asfloat(info.yz);
    }
    v*=basis.zw;
    float2 result=float2(basis.x*v.x-basis.y*v.y,basis.y*v.x+basis.x*v.y);
    return gradient ? result : result+asfloat(info.yz);
}

float2 mappedUV(float4 primary,SampleUV additional,uint flags,uint first,uint pose,uint bits,float scale,bool gradient) {
    uint slot=(bits>>8)&31u;
    uint count=(materialLayoutFeatures&(1u<<30))==0 ? 0u : (flags>>8)&31u;
    if (slot>=count) {
        if (slot==0) return primary.xy;
        if (slot==1) return primary.zw;
        if ((materialLayoutFeatures&32u)==0 || slot>=25) return 0;
#ifdef COSMIC_HIT_UVS
        // Match gatherUVs for untransformed slots on a material with a
        // compact binding table. Slots 0 and 1 live in the primary input.
        uint source=slot;
        if (count!=0) {
            if (slot-2>=count) return 0;
            source=nativeDirectory[nativeDirectory[first+16].w+2u*(slot-2)].x;
        }
        return hitUV(additional,source,scale,gradient);
#else
        float4 pair=additional.values[(slot-2)/2];
        return scale*((slot&1)!=0 ? pair.zw : pair.xy);
#endif
    }
    uint address=nativeDirectory[first+16].w+2u*slot;
    uint4 info=nativeDirectory[address];
    float4 basis;
    if (pose!=0) {
        uint row=pose+11+2*slot;
        info.yzw=asuint(materials[row].yzw);
        basis=materials[row+1];
    } else basis=asfloat(nativeDirectory[address+1]);
    float2 v=0;
    if (info.x<2) v=info.x==0 ? primary.xy : primary.zw;
    else if ((materialLayoutFeatures&32u)!=0) {
#ifdef COSMIC_HIT_UVS
        v=hitUV(additional,info.x,scale,gradient);
#else
        float4 pair=additional.values[slot/2];
        v=scale*((slot&1u)!=0 ? pair.zw : pair.xy);
#endif
    }
    return placeTextureUV(v,info,basis,gradient);
}
float2 textureUV(float4 primary,MaterialExtras extra,uint bits) {
#ifndef COSMIC_COMPACT_TRIANGLE
    return mappedUV(primary,extra.inputs.uv,extra.flags,extra.first,extra.pose,bits,1,false);
#else
    // Keep each operand explicit here and in textureDx/Dy. Selecting
    // from a SurfaceInputs parameter copies the entire UV palette.
#ifdef COSMIC_BASE_MAP_MATERIALS
    SampleUV sample=(SampleUV)0;
#else
    SampleUV sample={extra.inputs.corners,extra.inputs.bary,extra.inputs.valid};
#endif
    return mappedUV(primary,sample,extra.flags,extra.first,extra.pose,bits,1,false);
#endif
}

#include "NativeTextures.slang"

// Packed TextureSampler bits are shared with Assets/Material.hpp. Map
// the address independently at each level to avoid filtering across a
// clamped or mirrored boundary, including the last one-texel mip.
float4 samplerLevel(Sampler2DArray<float4> image, float3 uv, uint2 extent,
                    uint bits, uint level, bool point) {
    float2 size = float2(max(extent >> level, uint2(1)));
    uv.x = samplerAxis(uv.x, bits & 3u, size.x, point);
    uv.y = samplerAxis(uv.y, (bits >> 2) & 3u, size.y, point);
    return image.SampleLevel(uv, float(level));
}

[noinline]
float4 sampleConfigured(Sampler2DArray<float4> image, float3 uv, float2 tx, float2 ty, uint bits) {
    if ((materialFeatures & 1u) == 0 || bits == 0) return image.SampleGrad(uv,tx,ty);
    uint width, height, layers, levels;
    image.GetDimensions(0,width,height,layers,levels);
    uint2 extent = uint2(width,height);
    tx *= float2(extent);
    ty *= float2(extent);
    float lod = .5*log2(max(1e-20,max(dot(tx,tx),dot(ty,ty))));
    uint filter = (bits >> 5) & 7u;
    bool point = lod <= 0 ? (bits & 16u) != 0 : (filter & 1u) != 0;
    lod = filter == 1 || filter == 2 ? 0 : clamp(lod,0,float(levels-1));
    if (filter == 3 || filter == 4) lod = floor(lod+.5);
    uint level = uint(lod);
    float4 a = samplerLevel(image,uv,extent,bits,level,point);
    if (frac(lod) == 0 || level+1 >= levels) return a;
    return lerp(a,samplerLevel(image,uv,extent,bits,level+1,point),frac(lod));
}

[[vk::binding(8, 0)]] Sampler2DArray<float4> coarsePaint;
[[vk::binding(11, 0)]] Sampler2DArray<float4> halfPaint;
[vk::constant_id(2706)]
const uint streamTextures = 0;

// Negative indices select the permanent tail. Bit 23 in an integer
// address selects mip 1 in the tiered pool. Normalized UV gradients let
// the sampler use the active extent for both LOD and anisotropy.
static const float halfAddress = 8388608.0;
[noinline]
float4 residentBase(float3 uv, float2 tx, float2 ty, MaterialExtras extra) {
    uint bits = extra.sampling.x&255u;
    if (streamTextures != 0 && uv.z < 0)
        return sampleConfigured(coarsePaint,float3(uv.xy,-uv.z-1),tx,ty,bits);
    if (streamTextures == 2 && uv.z >= halfAddress)
        return sampleConfigured(halfPaint,float3(uv.xy,uv.z-halfAddress),tx,ty,bits);
    return sampleConfigured(paint,uv,tx,ty,bits);
}

[noinline]
float4 materialBase(float layer,float4 uv,float4 tx,float4 ty,MaterialExtras extra) {
    // Without a material directory there is no per-map UV or sampler
    // selection. Keep the resident mip and streaming selection intact.
    if ((materialFeatures & 1u) == 0)
        return residentBase(float3(uv.xy,layer),tx.xy,ty.xy,extra);
    if ((materialFeatures&4u)!=0 && nativeColorActive(extra))
        return nativeBaseColor(uv,tx,ty,extra);
    uint bits=extra.sampling.x;
    return residentBase(float3(textureUV(uv,extra,bits),layer),
                        textureDx(tx,extra,bits),textureDy(ty,extra,bits),extra);
}

// Match UnlitTexture. The historical lamp has no texture mode.
static const float unlitBaseColorMode = 1;
static const float unlitFrontColorMode = 2;
bool usesUnlitColor(float4 material) {
    return (material.y == 2 || material.y == 7) &&
           (material.z == unlitBaseColorMode || material.z == unlitFrontColorMode);
}
bool frontColorOnly(float4 material) {
    return (material.y == 2 || material.y == 7) && material.z == unlitFrontColorMode;
}

// glTF winding is local to the primitive. A mirrored node reverses the
// projected winding and preserves which side of the source is visible.
bool singleSided(uint index) {
    if (frontColorOnly(materials[index])) return true;
    if ((materialFeatures&129u)!=129u) return false;
    uint count,stride;
    materials.GetDimensions(count,stride);
    uint2 directory=uint2(materials[count-1].xy);
    uint size=directory.x|(directory.y<<16);
    return size!=0 && (uint(materials[2*size+index].z)&32768u)!=0;
}
bool reversedWinding(InstanceData instance) {
    // Reflections baked into animated vertices and applied at placement
    // are independent. If both are present the reversals cancel.
    float3x3 world=(float3x3)instance.world;
    return (instance.lower.w < 0) != reflectedFrame(world[0],world[1],world[2]);
}
bool visibleFace(uint index, bool front, InstanceData instance) {
    if (!singleSided(index)) return true;
    return front != reversedWinding(instance);
}

// The pinned opacity texture for resident layers contains level zero.
bool coveredResident(float4 material,float4 uv,float vertexAlpha,MaterialExtras extra) {
    uint bits = extra.sampling.x;
    float3 coord = float3(textureUV(uv,extra,bits),material.x);
    if ((materialFeatures & 1u) == 0 || bits == 0) return opacityMap.SampleLevel(coord,0).a * vertexAlpha >= material.w;
    uint width, height, layers, levels;
    opacityMap.GetDimensions(0,width,height,layers,levels);
    return samplerLevel(opacityMap,coord,uint2(width,height),bits,0,(bits & 16u) != 0).a * vertexAlpha >= material.w;
}

// Ray, voxel and cache candidates have no fragment derivatives.
[noinline]
bool covered(float4 material,float4 uv,uint materialIndex,float vertexAlpha,SurfaceInputs inputs) {
    if ((materialAttributes&64u)==0 || material.w<=0) return true;
    MaterialExtras extra=materialExtras(materialIndex);
    extra.inputs=inputs;
    if ((materialFeatures&4u)!=0 && nativeColorActive(extra))
        return nativeAlpha(extra,uv)*vertexAlpha>=material.w;
    return coveredResident(material,uv,vertexAlpha,extra);
}

// Use the same footprint and independent opacity sampler as base color.
// The forward passes can reuse their already filtered, tinted sample.
bool coveredSample(float4 material,float4 uv,float vertexAlpha,MaterialExtras extra,float tintedAlpha) {
    if ((materialAttributes&64u)==0 || material.w<=0) return true;
    if ((materialFeatures&4u)!=0 && nativeColorActive(extra)) return tintedAlpha>=material.w;
    return coveredResident(material,uv,vertexAlpha,extra);
}
[noinline]
bool coveredRaster(float4 material,float4 uv,uint materialIndex,float vertexAlpha,SurfaceInputs inputs) {
    if ((materialAttributes&64u)==0 || material.w<=0) return true;
    MaterialExtras extra=materialExtras(materialIndex);
    extra.inputs=inputs;
    if ((materialFeatures&4u)!=0 && nativeColorActive(extra))
        return nativeBaseColor(uv,ddx(uv),ddy(uv),extra).a*vertexAlpha>=material.w;
    return coveredResident(material,uv,vertexAlpha,extra);
}

#ifdef COSMIC_RAY_QUERY
#include "GeometryStreams.slang"

bool coveredHit(uint draw, uint triangle, float2 barycentric) {
    uint4 packet = drawPackets[draw];
    float4 material = materials[packet.z];
    if ((materialAttributes&64u)==0 || material.w <= 0) return true;
    uint start = packet.x + 3*triangle;
    float4 a = asfloat(vertexStream.Load4(40*indexStream[start]+24));
    float4 b = asfloat(vertexStream.Load4(40*indexStream[start+1]+24));
    float4 c = asfloat(vertexStream.Load4(40*indexStream[start+2]+24));
    float3 w = float3(1-barycentric.x-barycentric.y,barycentric);
    float alpha = vertexTint(indexStream[start],indexStream[start+1],indexStream[start+2],w).a;
    uint3 indices=uint3(indexStream[start],indexStream[start+1],indexStream[start+2]);
    // A material assigned to existing geometry can reference a sparse
    // color or opacity stream even when the mesh has no other maps.
    SurfaceInputs additional=(SurfaceInputs)0;
    if ((materialLayoutFeatures&32u)!=0 && ((materialFeatures&((256u<<11)|(1u<<30)|(1u<<31)))!=0 ||
        materialExtras(packet.z).sampling.x>=512u))
        additional=triangleInputs(indices,w,0,0,packet.z);
    return covered(material,a + (b-a)*barycentric.x + (c-a)*barycentric.y,packet.z,alpha,additional);
}

[noinline]
bool coveredRayHit(uint draw, uint triangle, float2 barycentric, float3 localDirection,uint interior=0xffffffffu) {
    uint4 packet = drawPackets[draw];
    if (singleSided(packet.z)) {
        uint first = packet.x + 3*triangle;
        float3 a = vertexPosition(indexStream[first]);
        float3 b = vertexPosition(indexStream[first+1]);
        float3 c = vertexPosition(indexStream[first+2]);
        // Projected BLAS triangles are in world space. Compare the
        // original winding with the transformed ray. Positive lengths
        // cancel from the sign, and raw local edges may overflow a cross.
        InstanceData placement=instances[packet.y];
        float3 e=b-a, f=c-a;
        if (projectedInstance(placement)) {
            localDirection=frameDirection(mul(localDirection,(float3x3)placement.normal));
            e=frameDirection(e);
            f=frameDirection(f);
        }
        float facing=dot(cross(e,f),localDirection);
        // This ray is already local to the placement.
        if (placement.lower.w<0) facing=-facing;
        bool exiting=interior==packet.y && materials[packet.z].y==8;
        if (exiting ? facing<=0 : facing>=0) return false;
    }
    return coveredHit(draw,triangle,barycentric);
}
#endif
