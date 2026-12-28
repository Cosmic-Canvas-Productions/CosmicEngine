#pragma once
#include "TextureSampling.slang"
// Matches the row order in Vulkan/NativeTextures.hpp. Each image entry
// points at a series of (width,height,first texel,mip count) rows. A
// texel index is local to the sRGB or linear image, including at a seam.
// Bit 31 marks wide samples. Bits 29..30 encode FloatTexture, so a
// floating map bypasses the normalized color transfer even in RGB slots.
[[vk::binding(16, 0)]] Texture2DArray<float4> nativeData;
[[vk::binding(17, 0)]] Texture2DArray<float4> nativeColor;

// A direct game-side TexturePatch replaces its post-factor resident
// channel. Other channels continue using the authored texture data.
bool nativeColorActive(MaterialExtras extra) {
    return (extra.flags&9u)==1u;
}
bool nativeSurfaceActive(MaterialExtras extra) {
    return (extra.flags&17u)==1u;
}
// The per-frame block holds only the four base factor rows and the
// seven physical factor rows. Images and samplers stay at their native
// addresses, including when a texture override changes residency.
float4 materialFactors(MaterialExtras extra,uint row) {
    if (extra.pose!=0) return materials[extra.pose+row];
    return asfloat(nativeDirectory[extra.first+(row<4 ? 4+row : 16+row)]);
}

uint nativeMap(MaterialExtras extra, uint map) {
    if ((materialFeatures & (256u << map)) == 0) return 0;
    return nativeDirectory[extra.first+map/4u][map%4u];
}
float2 nativeAdjust(MaterialExtras extra,uint map) {
    if ((materialFeatures&(1u<<31))==0 || (extra.flags&64u)==0) return float2(0,1);
    uint address=nativeDirectory[extra.first+26].w;
    float4 pair=asfloat(nativeDirectory[address+map/2]);
    return (map&1u)!=0 ? pair.zw : pair.xy;
}
float nativeHalo(MaterialExtras extra) {
    if ((materialFeatures&(1u<<31))==0 || (extra.flags&128u)==0) return 1;
    return asfloat(nativeDirectory[extra.first+19].w);
}
uint nativeWord(int4 cell) {
    uint4 bytes=uint4(nativeData.Load(cell)*255+.5);
    return bytes.x | (bytes.y<<8) | (bytes.z<<16) | (bytes.w<<24);
}
[noinline]
float4 nativeFloatTexel(uint address,uint encoding) {
    address*=encoding==3 ? 4u : 2u;
    int4 cell=int4(address&1023u,(address>>10)&1023u,address>>20,0);
    uint a=nativeWord(cell),b=nativeWord(cell+int4(1,0,0,0));
    if (encoding==1) return float4(unpackHalf2x16ToFloat(a),unpackHalf2x16ToFloat(b));
    if (encoding==2) return float4(asfloat(a),asfloat(b),0,1);
    return asfloat(uint4(a,b,nativeWord(cell+int4(2,0,0,0)),nativeWord(cell+int4(3,0,0,0))));
}
float4 nativeTexel(uint address, bool srgb, uint layoutCode) {
    if ((additionalMaterialFeatures&(1u<<20))!=0 && (layoutCode&3u)!=0)
        return nativeFloatTexel(address,layoutCode&3u);
    bool wide=layoutCode!=0;
    if (wide) address*=2u;
    int4 cell=int4(address&1023u,(address>>10)&1023u,address>>20,0);
    if (!wide) return srgb ? nativeColor.Load(cell) : nativeData.Load(cell);
    // Each aligned pair fits in one row. Reconstruct the little-endian
    // normalized values before decoding colors and evaluating the filter.
    float4 a=nativeData.Load(cell), b=nativeData.Load(cell+int4(1,0,0,0));
    float4 value=(float4(a.xz,b.xz)+256*float4(a.yw,b.yw))*(1.0/257.0);
    if (srgb) {
        float3 rgb=value.rgb;
        value.rgb=select(rgb<=.04045,rgb/12.92,pow((rgb+.055)/1.055,float3(2.4)));
    }
    return value;
}
[noinline]
float4 nativeLevel(uint4 info, float2 uv, uint bits, bool point, bool srgb, bool coverage) {
    float x,y;
    uint2 u=nativeAxis(uv.x,bits&3u,info.x,x,point);
    uint2 v=nativeAxis(uv.y,(bits>>2)&3u,info.y,y,point);
    uint2 row=info.z+v*info.x;
    uint layoutCode=(materialLayoutFeatures&(1u<<22))!=0 ? info.w>>29 : 0u;
    if (point) {
        float4 texel=nativeTexel(row.x+u.x,srgb,layoutCode);
        if (coverage) texel.rgb*=texel.a;
        return texel;
    }
    float4 a=nativeTexel(row.x+u.x,srgb,layoutCode);
    float4 b=nativeTexel(row.x+u.y,srgb,layoutCode);
    float4 c=nativeTexel(row.y+u.x,srgb,layoutCode);
    float4 d=nativeTexel(row.y+u.y,srgb,layoutCode);
    if (coverage) {
        a.rgb*=a.a;
        b.rgb*=b.a;
        c.rgb*=c.a;
        d.rgb*=d.a;
    }
    return lerp(lerp(a,b,x),lerp(c,d,x),y);
}

// Keep RGB associated with coverage across the entire filter. A
// transparent neighbor must contribute neither color nor darkness
// when a trilinear or anisotropic footprint straddles a silhouette.
float4 straightColor(float4 value,bool coverage) {
    if (coverage && value.a>0) value.rgb/=value.a;
    return value;
}

// Wrap and filter in the image's own coordinate system. Never let a tap
// fall into another map packed into the same row. The default anisotropic
// filter uses up to eight taps along a foreshortened footprint.
[noinline]
float4 nativeSample(uint address,float2 uv,float2 tx,float2 ty,uint bits,bool srgb,bool coverage) {
    if (address==0) return float4(1);
    uint4 base=nativeDirectory[address];
    base.w&=0x1fffffffu;
    NativeFootprint f=nativeFootprint(base.xy,base.w,tx,ty,bits);
    uint level=uint(f.lod);
    // A single nearest sample can retain even hidden source RGB exactly.
    bool associate=coverage && (!f.point || f.levels>1 || f.taps>1);
    float4 sum=0;
    [loop] for (uint tap=0;tap<f.taps;++tap) {
        float2 at=uv+f.stepUV*(float(tap)+.5-.5*float(f.taps));
        float4 value=0;
        [loop] for (uint mip=0;mip<f.levels;++mip) {
            float4 sample=nativeLevel(nativeDirectory[address+level+mip],at,bits,f.point,srgb,associate);
            value=mip==0 ? sample : lerp(value,sample,frac(f.lod));
        }
        sum+=value;
    }
    return straightColor(sum/float(f.taps),associate);
}

float2 textureDx(float4 primary,MaterialExtras extra,uint bits) {
#ifndef COSMIC_COMPACT_TRIANGLE
    return mappedUV(primary,extra.inputs.tx,extra.flags,extra.first,extra.pose,bits,extra.inputs.footprint,true);
#else
#ifdef COSMIC_BASE_MAP_MATERIALS
    SampleUV sample=(SampleUV)0;
#else
    SampleUV sample={extra.inputs.corners,extra.inputs.baryX,extra.inputs.valid};
#endif
    return mappedUV(primary,sample,extra.flags,extra.first,extra.pose,bits,extra.inputs.footprint,true);
#endif
}
float2 textureDy(float4 primary,MaterialExtras extra,uint bits) {
#ifndef COSMIC_COMPACT_TRIANGLE
    return mappedUV(primary,extra.inputs.ty,extra.flags,extra.first,extra.pose,bits,extra.inputs.footprint,true);
#else
#ifdef COSMIC_BASE_MAP_MATERIALS
    SampleUV sample=(SampleUV)0;
#else
    SampleUV sample={extra.inputs.corners,extra.inputs.baryY,extra.inputs.valid};
#endif
    return mappedUV(primary,sample,extra.flags,extra.first,extra.pose,bits,extra.inputs.footprint,true);
#endif
}
// Operator numbers match TextureStep and the file converter. A layer
// is sampled in its own coordinate system and transfer function before
// any of these straight-alpha, linear-space operations run.
float layerLuminance(float3 v) { return dot(v,float3(.3,.59,.11)); }
float layerMinimum(float3 v) { return min(v.r,min(v.g,v.b)); }
float layerSpan(float3 v) { return max(v.r,max(v.g,v.b))-layerMinimum(v); }
float3 layerSaturation(float3 v,float amount) {
    float span=layerSpan(v);
    return span>0 ? (v-layerMinimum(v))*(amount/span) : float3(0);
}
float3 layerLuminosity(float3 v,float value) {
    v+=value-layerLuminance(v);
    float lo=layerMinimum(v),hi=max(v.r,max(v.g,v.b));
    if (lo<0) v=value+(v-value)*(value/(value-lo));
    if (hi>1) v=value+(v-value)*((1-value)/(hi-value));
    return v;
}
float3 layerBurn(float3 a,float3 b) {
    return select(b>0,max(0,1-(1-a)/max(b,1e-20)),float3(0));
}
float3 layerDodge(float3 a,float3 b) {
    return select(b<1,min(1,a/max(1-b,1e-20)),select(a>0,float3(1),float3(0)));
}
float3 layerHardLight(float3 a,float3 b) {
    return select(b<=.5,2*a*b,1-2*(1-a)*(1-b));
}
[noinline]
float3 layerBlend(uint mode,float3 a,float3 b) {
    switch (mode) {
    case 2: case 15: return min(1,a+b);
    case 3: return a*b;
    case 4: return min(1,2*a*b);
    case 8: return min(a,b);
    case 9: return layerBurn(a,b);
    case 10: return max(0,a+b-1);
    case 11: return layerLuminance(b)<layerLuminance(a) ? b : a;
    case 12: return max(a,b);
    case 13: return 1-(1-a)*(1-b);
    case 14: return layerDodge(a,b);
    case 16: return layerLuminance(b)>layerLuminance(a) ? b : a;
    case 17: {
        float3 d=select(a<=.25,((16*a-12)*a+4)*a,sqrt(max(0,a)));
        return select(b<=.5,a-(1-2*b)*a*(1-a),a+(2*b-1)*(d-a));
    }
    case 18: return layerHardLight(a,b);
    case 19: return select(b<=.5,layerBurn(a,2*b),layerDodge(a,2*b-1));
    case 20: return saturate(a+2*b-1);
    case 21: return select(b<=.5,min(a,2*b),max(a,2*b-1));
    case 22: return select(a+b>=1,float3(1),float3(0));
    case 23: return abs(a-b);
    case 24: return a+b-2*a*b;
    case 25: return max(0,a-b);
    case 26: return select(b>0,min(1,a/max(b,1e-20)),select(a>0,float3(1),float3(0)));
    case 27: return layerLuminosity(layerSaturation(b,layerSpan(a)),layerLuminance(a));
    case 28: return layerLuminosity(layerSaturation(a,layerSpan(b)),layerLuminance(a));
    case 29: return layerLuminosity(b,layerLuminance(a));
    case 30: return layerLuminosity(a,layerLuminance(b));
    case 31: return layerHardLight(b,a);
    default: return b;
    }
}
float4 layerOver(float4 a,float4 b,uint operation,float weight,uint seed) {
    uint mode=operation&31u;
    if (mode==7) {
        // Use the surface texel as a stable stochastic coverage domain,
        // keeping shadow, picking and primary samples in agreement.
        seed^=seed>>16;
        seed*=0x7feb352du;
        seed^=seed>>15;
        seed*=0x846ca68bu;
        seed^=seed>>16;
        return float(seed>>8)*(1.0/16777216.0)<b.a*weight ? b : a;
    }
    if ((operation&64u)!=0) return float4(b.rgb,b.a*weight);
    if (mode==6) return lerp(a,b,weight);
    float alpha=b.a*weight;
    if (alpha<=0) return a;
    float under=a.a*(1-alpha);
    float3 blended=lerp(b.rgb,layerBlend(mode,a.rgb,b.rgb),a.a);
    return float4((alpha*blended+under*a.rgb)/(alpha+under),alpha+under);
}

// A tagged socket points to one header and a bounded postfix program.
// The CPU validator checks every sampled image, opcode and stack access.
bool nativeExpression(uint address) {
    // Additional bits 16..19 select map, rotation, IOR and filter
    // programs independently. A constant tint alone needs no evaluator.
    return (additionalMaterialFeatures&(1u<<16))!=0 && (address&0x80000000u)!=0;
}
[noinline]
float4 expressionSample(MaterialExtras extra,uint address,uint primary,float4 uv,float4 tx,float4 ty,
                        bool srgb,bool coverage,bool baseOnly,float2 offset) {
    uint start=address&0x7fffffffu;
    uint4 header=nativeDirectory[start];
    float4 values[12]={};
    uint depths=0;
    uint seed=0;
    [loop] for (uint i=0;i<header.x;++i) {
        uint4 step=nativeDirectory[start+1+i];
        if (step.x==0) {
            uint bits=step.z==0xffffffffu ? primary : step.z;
            float2 st=0,dx=0,dy=0;
            if ((bits&(1u<<24))!=0) {
                uint source=(bits>>8)&65535u;
                if (source<2) {
                    st=source==0 ? uv.xy : uv.zw;
                    dx=source==0 ? tx.xy : tx.zw;
                    dy=source==0 ? ty.xy : ty.zw;
                }
#ifndef COSMIC_BASE_MAP_MATERIALS
                else if ((materialLayoutFeatures&32u)!=0) {
                    // Pull the three mesh coordinates only when a layer
                    // needs a stream beyond the ordinary material slots.
                    uint3 ids=extra.inputs.corners;
                    float2 a=vertexUV(ids.x,source);
                    float2 u=vertexUV(ids.y,source)-a;
                    float2 v=vertexUV(ids.z,source)-a;
                    st=a+u*extra.inputs.bary.x+v*extra.inputs.bary.y;
                    dx=(u*extra.inputs.baryX.x+v*extra.inputs.baryX.y)*extra.inputs.footprint;
                    dy=(u*extra.inputs.baryY.x+v*extra.inputs.baryY.y)*extra.inputs.footprint;
                }
#endif
                bits&=255u;
            } else {
                st=textureUV(uv,extra,bits);
                if (!baseOnly) {
                    dx=textureDx(tx,extra,bits);
                    dy=textureDy(ty,extra,bits);
                }
            }
            if (!baseOnly) st+=offset.x*dx+offset.y*dy;
            if (step.w!=0) {
                uint matrixRow=step.w;
                uint4 first=nativeDirectory[matrixRow];
                if (first.w!=0 && extra.pose!=0) {
                    // Direct file inputs fetch the raw vertex stream above.
                    // Keyed placements occupy rows after the local sockets.
                    uint row=extra.pose+11+2*(first.w-1);
                    uint4 placement=asuint(materials[row]);
                    float4 basis=materials[row+1];
                    st=placeTextureUV(st,placement,basis,false);
                    dx=placeTextureUV(dx,placement,basis,true);
                    dy=placeTextureUV(dy,placement,basis,true);
                    matrixRow+=2;
                    first=nativeDirectory[matrixRow];
                }
                float3 u=asfloat(first.xyz);
                float3 v=asfloat(nativeDirectory[matrixRow+1].xyz);
                st=float2(dot(u,float3(st,1)),dot(v,float3(st,1)));
                dx=float2(dot(u.xy,dx),dot(v.xy,dx));
                dy=float2(dot(u.xy,dy),dot(v.xy,dy));
            }
            uint4 info=nativeDirectory[step.y];
            if (header.y!=0) {
                float x,y;
                uint2 u=nativeAxis(st.x,bits&3u,info.x,x,true);
                uint2 v=nativeAxis(st.y,(bits>>2)&3u,info.y,y,true);
                seed=v.x*info.x+u.x;
            }
            float4 value;
            if (baseOnly) {
                bool point=(bits&16u)!=0;
                bool associate=coverage && !point;
                value=straightColor(nativeLevel(info,st,bits,point,srgb,associate),associate);
            } else value=nativeSample(step.y,st,dx,dy,bits,srgb,coverage);
            values[depths++]=value;
        } else {
            float4 b=values[--depths];
            float4 a=0;
            if ((step.x&64u)==0) a=values[--depths];
            bool swap=(step.x&128u)!=0;
            float4 value=layerOver(swap ? b : a,swap ? a : b,step.x,asfloat(step.w),seed+i*0x9e3779b9u);
            values[depths++]=value;
        }
    }
    return values[0];
}

// The -mm controls are applied in the input's linear space before the
// independently authored material multiplier. RGB controls leave alpha
// intact on color maps, including glossiness packed into specular alpha.
float4 adjustedSample(MaterialExtras extra,uint map,float4 texel,bool color) {
    float2 control=nativeAdjust(extra,map);
    float4 value=texel*control.y+control.x;
    // A negative bias can darken a color to black. Preserve above-white
    // energy and leave signed data inputs (height, normals) unrestricted.
    if (color) value=float4(max(value.rgb,0),map==0 && (extra.flags&(1u<<13))!=0 ? 1 : texel.a);
    return value;
}
float angularOpacity(MaterialExtras extra,float3 n,float3 view) {
    if ((extra.flags&11u)!=3u) return 1;
    float halo=nativeHalo(extra);
    if (halo==1) return 1;
    float facing=saturate(abs(dot(n,view))*rsqrt(max(1e-20,dot(n,n))));
    return 1-facing*(1-halo);
}
float4 nativeChannel(MaterialExtras extra,uint map,float4 uv,float4 tx,float4 ty,uint bits,bool srgb,bool coverage=false) {
    uint address=map>=14 ? opticalAddress(extra,map-14) : nativeMap(extra,map);
    float4 texel;
    if (nativeExpression(address))
        texel=expressionSample(extra,address,bits,uv,tx,ty,srgb,coverage || map==0,false,0);
    else texel=nativeSample(address,textureUV(uv,extra,bits),textureDx(tx,extra,bits),
                            textureDy(ty,extra,bits),bits,srgb,coverage);
    return adjustedSample(extra,map,texel,srgb);
}
float scalarComponent(float4 texel,uint channel) {
    return channel==4 ? dot(texel.rgb,float3(.2126,.7152,.0722)) : texel[channel&3u];
}
// A zero selector keeps the packed glTF convention. Interchange maps
// carry an explicit selector and use the exact same filtering and UVs.
uint layerChannel(uint bits) { return (bits>>13)&7u; }
float layerValue(float4 texel,uint bits,float standard) {
    uint selector=layerChannel(bits);
    return selector!=0 ? scalarComponent(texel,selector-1u) : standard;
}
float scaledValue(float value,uint bits) {
    return (bits&65536u)!=0 ? 1-value : value;
}
float scalarValue(float4 rgba,uint4 binding) {
    float x=scalarComponent(rgba,binding.y);
    return scaledValue((binding.z!=0 ? 1-x : x)*asfloat(binding.w),binding.x);
}
// A cutout or shadow ray has a zero-width footprint. Avoid evaluating
// the full derivative filter and mip selection inside traversal loops.
[noinline]
float4 nativeAtBase(MaterialExtras extra,uint map,float4 uv,uint bits,bool srgb,bool coverage=false) {
    uint address=map>=14 ? opticalAddress(extra,map-14) : nativeMap(extra,map);
    if (address==0) return float4(1);
    if (nativeExpression(address)) {
        float4 value=expressionSample(extra,address,bits,uv,0,0,srgb,coverage || map==0,true,0);
        return adjustedSample(extra,map,value,srgb);
    }
    bool point=(bits&16u)!=0;
    float2 st=textureUV(uv,extra,bits);
    bool associate=coverage && !point && (map!=0 || (extra.flags&(1u<<13))==0);
    float4 texel=straightColor(nativeLevel(nativeDirectory[address],st,bits,point,srgb,associate),associate);
    return adjustedSample(extra,map,texel,srgb);
}
[noinline]
float nativeAlpha(MaterialExtras extra,float4 uv) {
    if ((extra.flags&2u)==0) return 1;
    float alpha=materialFactors(extra,0).w;
    if ((extra.flags&(1u<<13))==0) alpha*=nativeAtBase(extra,0,uv,extra.sampling.x,true).a;
    if (nativeMap(extra,11)!=0) {
        uint4 binding=nativeDirectory[extra.first+11];
        alpha*=saturate(scalarValue(nativeAtBase(extra,11,uv,binding.x,false),binding));
    }
    return alpha;
}
float scalarMap(MaterialExtras extra,uint index,float4 uv,float4 tx,float4 ty) {
    uint4 binding=nativeDirectory[extra.first+index];
    return scalarValue(nativeChannel(extra,index,uv,tx,ty,binding.x,false),binding);
}

[noinline]
float4 nativeBaseColor(float4 uv,float4 tx,float4 ty,MaterialExtras extra) {
    bool alpha=(extra.flags&2u)!=0;
    uint bits=extra.sampling.x;
    float4 color=nativeChannel(extra,0,uv,tx,ty,bits,true,alpha && (extra.flags&(1u<<13))==0);
    color*=materialFactors(extra,0);
    if (!alpha) color.a=1;
    else if (nativeMap(extra,11)!=0) color.a*=saturate(scalarMap(extra,11,uv,tx,ty));
    return color;
}

float2 nativeNormal(float3 sample, float scale) {
    float3 n=sample*2-1;
    n.xy*=float2(scale,-scale);
    n.z=max(n.z,0);
    return .5+.5*n.xy*rsqrt(max(1e-20,dot(n,n)));
}

[noinline]
float2 nativeBump(MaterialExtras extra,float4 uv,float4 tx,float4 ty,float2 normal) {
    uint address=nativeMap(extra,12);
    if (address==0) return normal;
    uint4 binding=nativeDirectory[extra.first+12];
    bool program=nativeExpression(address);
    float2 dx=textureDx(tx,extra,binding.x), dy=textureDy(ty,extra,binding.x);
    float2 st=textureUV(uv,extra,binding.x);
    float2 step=float2(.5,.5);
    if (!program) step=rcp(float2(nativeDirectory[address].xy));
    float2 gradient=0;
    float negative=0;
    [loop] for (uint tap=0;tap<4;++tap) {
        uint axis=tap>>1;
        float2 offset=axis==0 ? float2(step.x,0) : float2(0,step.y);
        bool positive=(tap&1u)!=0;
        if (!positive) offset=-offset;
        float4 sample;
        // A layered height field may have no single common UV. Take
        // central differences of the complete field in pixel space.
        if (program) sample=expressionSample(extra,address,binding.x,uv,tx,ty,false,false,false,offset);
        else sample=nativeSample(address,st+offset,dx,dy,binding.x,false,false);
        float height=scalarValue(sample,binding);
        if (positive) gradient[axis]=(height-negative)*.5/step[axis];
        else negative=height;
    }
    // A constant bias cancels in the gradient. Applying the gain once
    // after differencing avoids cancellation under large offsets.
    gradient*=nativeAdjust(extra,12).y;
    // Transport the slope through the screen derivatives when a separate
    // normal image establishes a different tangent frame.
    if (program || ((binding.x^extra.sampling.z)&3840u)!=0) {
        float2 x=textureDx(tx,extra,extra.sampling.z), y=textureDy(ty,extra,extra.sampling.z);
        float det=x.x*y.y-y.x*x.y;
        if (abs(det)<1e-20) return normal;
        float dhx=program ? gradient.x : dot(dx,gradient);
        float dhy=program ? gradient.y : dot(dy,gradient);
        gradient=float2(dhx*y.y-dhy*x.y,dhy*x.x-dhx*y.x)/det;
    }
    float2 tilt=2*normal-1;
    float z=sqrt(max(1e-8,1-dot(tilt,tilt)));
    float3 n=normalize(float3(tilt/z+float2(-gradient.x,gradient.y),1));
    return .5+.5*n.xy;
}

// Mesh-space thickness is measured along a ray. Converting that ray
// back to mesh space accounts for nonuniform scaling, rotation and shear.
float worldThickness(float4x4 normals,float3 direction,float thickness) {
    // A collapsed surface has no volume along a crossing ray.
    if (normals[3][3]<=0) return 0;
    float3 local=mul(direction,(float3x3)normals);
    float size=length(local);
    if (size>1e-20 && isfinite(size)) return thickness/size;
    // Keep a finite metric when converting between very different
    // mesh and world units. The squared length need not fit in a float.
    float scale=max(abs(local.x),max(abs(local.y),abs(local.z)));
    return scale>0 && isfinite(scale) ? (thickness/scale)/length(local/scale) : 0;
}
float3 volumeTransmittance(float4 absorption,float distance) {
    if (distance<=0 || absorption.a>=3.40282346e38) return 1;
    float steps=distance/absorption.a;
    if (steps<=0) return 1;
    float3 opticalDepth=log2(max(absorption.rgb,1e-38));
    return select(absorption.rgb>0,exp2(opticalDepth*min(steps,3.40282346e38)),float3(0));
}

// The last ten bindings extend the original directory. Keep a single
// sampling site for the variable maps to avoid duplicating the filter.
uint opticalMask(MaterialExtras extra) {
    if ((((materialLayoutFeatures>>23)&127u)|(additionalMaterialFeatures&512u))==0 || extra.flags==0) return 0;
    return nativeDirectory[extra.first+26].z;
}
uint opticalAddress(MaterialExtras extra,uint index) {
    return nativeDirectory[extra.first+14+index/4][index%4];
}
uint opticalSampler(MaterialExtras extra,uint index) {
    return nativeDirectory[extra.first+17+index/4][index%4];
}
float4 opticalFactor(MaterialExtras extra,uint index) {
    return materialFactors(extra,4+index);
}
float colorPeak(float3 c) { return max(c.r,max(c.g,c.b)); }

// Apply physical bounds only after combining the signed map adjustment
// and the material factor. RGB fractions keep their chromaticity.
float4 opticalFraction(float4 layer) {
    return float4(transportFraction(layer.rgb),saturate(layer.a));
}

// The upper address is absent on ordinary materials. The three
// extension programs share one metadata block but sample independent
// coordinates and transfer functions, including on zero-width rays.
uint extendedPrograms(MaterialExtras extra) {
    if ((materialFeatures&(1u<<31))==0 || (extra.flags&1u)==0) return 0;
    return nativeDirectory[extra.first+3].w>>5;
}

[noinline]
float sampledIndex(MaterialExtras extra,float4 uv,float4 tx,float4 ty,bool baseOnly) {
    float ior=materialFactors(extra,3).z;
    // glTF zero is the infinity sentinel. A dark sampled map is not.
    if (ior==0) return 1e20;
    if ((additionalMaterialFeatures&(1u<<18))==0) return ior;
    uint address=extendedPrograms(extra);
    if (address==0) return ior;
    uint4 header=nativeDirectory[address];
    if (header.y==0) return ior;
    float4 value=expressionSample(extra,header.y,0,uv,tx,ty,false,false,baseOnly,0);
    float2 adjust=asfloat(nativeDirectory[address+2].xy);
    float index=scalarComponent(value,(header.w>>8)&7u)*adjust.y+adjust.x;
    // Keep reciprocal and refraction math finite even for zero, signed
    // gain or very high values. At either bound FP32 F0 rounds to one.
    return clamp(ior*index,1e-8,1e20);
}

[noinline]
float4 transmissionFilter(MaterialExtras extra,float4 uv,float4 tx,float4 ty,bool baseOnly) {
    uint address=extendedPrograms(extra);
    if (address==0) return 0;
    uint4 header=nativeDirectory[address];
    uint mode=header.w&255u;
    if (mode==0) return 0;
    float3 tint=asfloat(nativeDirectory[address+1].rgb);
    if ((additionalMaterialFeatures&(1u<<19))!=0 && header.z!=0) {
        uint selector=header.w>>16;
        float4 value=expressionSample(extra,header.z,0,uv,tx,ty,selector==0,false,baseOnly,0);
        float3 rgb=selector==0 ? value.rgb : float3(scalarComponent(value,selector-1u));
        float2 adjust=asfloat(nativeDirectory[address+2].zw);
        // Restore the authored energy before capping the weighted
        // physical fraction. Both controls share an exact binary scale.
        float scale=asfloat(nativeDirectory[address+1].w);
        float3 dye=max(0,rgb*adjust.y+adjust.x);
        float3 transmitted=tint*dye;
        tint=transmitted/max(scale,colorPeak(transmitted));
    }
    return float4(tint,float(mode));
}

// Negative alpha distinguishes a weighted dielectric from the older
// RGB specular-glossiness model. Preserve zero-strength dielectrics
// explicitly so they do not regain a grazing lobe on reconstruction.
float4 weightedReflectance(float4 spec,float ior,uint mask) {
    // A colored F0 authored alongside sheen or anisotropy has no
    // dependency on the material's separate index of refraction.
    spec.a=saturate(spec.a);
    if ((mask&128u)!=0) return float4(transportFraction(spec.rgb*spec.a),1);
    float r=(ior-1)/(ior+1);
    float3 f0=saturate(spec.rgb*(r*r))*spec.a;
    return float4(f0,spec.a>0 ? -max(spec.a,5.96046448e-8) : -2);
}
float specularWeight(float alpha) { return alpha < -1 ? 0 : -alpha; }

[noinline]
float4 dielectricReflectance(MaterialExtras extra,float4 uv,float4 tx,float4 ty) {
    float4 value=opticalFactor(extra,0);
    [loop] for (uint k=0;k<2;++k) {
        uint address=opticalAddress(extra,k);
        if (address==0) continue;
        uint bits=opticalSampler(extra,k);
        float4 texel=nativeChannel(extra,14+k,uv,tx,ty,bits,k==1);
        if (k==0) value.a*=layerValue(texel,bits,texel.a);
        else value.rgb*=texel.rgb;
    }
    uint mask=opticalMask(extra);
    float ior=(mask&128u)!=0 ? 1.5 : sampledIndex(extra,uv,tx,ty,false);
    return weightedReflectance(value,ior,mask);
}

// A clearcoat can reference the same linear maps as the substrate.
// Preserve the samples before roughness scaling, surface packing, normal
// strength and bump mapping. The two lobes keep independent responses.
struct SubstrateSamples {
    float3 normal;
    float roughness;
};

[noinline]
float4 nativeSurface(float4 uv,float4 tx,float4 ty,MaterialExtras extra,out float4 reflectance,
                     out SubstrateSamples samples) {
    samples=(SubstrateSamples)0;
    bool specular=(extra.flags&4u)!=0;
    reflectance=0;
    if ((materialLayoutFeatures&(1u<<23))!=0 && (opticalMask(extra)&1u)!=0)
        reflectance=dielectricReflectance(extra,uv,tx,ty);
    if (!nativeSurfaceActive(extra) && !specular) return 0;
    float4 f=materialFactors(extra,1);
    float4 texel=nativeChannel(extra,1,uv,tx,ty,extra.sampling.y&4095u,specular);
    samples.roughness=texel.g;
    float4 packed=float4(.5,.5,saturate(f.xy*texel.gb));
    if (specular) {
        reflectance=float4(transportFraction(texel.rgb*f.rgb),1);
        if (!nativeSurfaceActive(extra)) return 0;
        packed.zw=float2(1-texel.a*f.a,0);
    }
    uint constants=nativeDirectory[extra.first+3].w;
    if ((constants&1u)!=0) packed.z=asfloat(nativeDirectory[extra.first+9].w);
    if ((constants&2u)!=0) packed.w=asfloat(nativeDirectory[extra.first+10].w);
    if (nativeMap(extra,9)!=0) packed.z=saturate(scalarMap(extra,9,uv,tx,ty));
    if (nativeMap(extra,10)!=0) packed.w=saturate(scalarMap(extra,10,uv,tx,ty));
    if (nativeMap(extra,13)!=0) {
        float exponent=max(0,scalarMap(extra,13,uv,tx,ty));
        packed.z=sqrt(sqrt(2/(exponent+2)));
    }
    uint normal=nativeMap(extra,2);
    if (normal!=0) {
        samples.normal=nativeChannel(extra,2,uv,tx,ty,extra.sampling.z,false).rgb;
        packed.xy=nativeNormal(samples.normal,materialFactors(extra,2).x);
    }
    packed.xy=nativeBump(extra,uv,tx,ty,packed.xy);
    return packed;
}

[noinline]
float4 nativeLighting(float4 uv,float4 tx,float4 ty,MaterialExtras extra) {
    float3 light=nativeChannel(extra,3,uv,tx,ty,extra.sampling.w&4095u,true).rgb;
    uint bits=extra.sampling.w>>12;
    float4 sample=nativeChannel(extra,4,uv,tx,ty,bits,false);
    float occlusion=layerValue(sample,bits,sample.r);
    float visibility=saturate(lerp(1,occlusion,materialFactors(extra,2).y));
    return float4(extra.lighting.rgb*light,visibility);
}

struct MaterialFilm {
    float coat,roughness,transmission,ior;
    float4 throughTint;
    float2 normal;
    uint normalFlags;
    bool hasNormal;
};

// Equal directory addresses identify the same mip chain. The complete
// sampler word also includes the UV set and transform. Reject independent
// map adjustments, expression programs and raw surface replacements.
bool sharedCoatSample(MaterialExtras extra,uint address,uint substrate,uint samplerBits,uint substrateBits) {
    return nativeSurfaceActive(extra) && (extra.flags&64u)==0 && address!=0 &&
           samplerBits==substrateBits && !nativeExpression(address) && address==nativeMap(extra,substrate);
}

[noinline]
MaterialFilm materialFilm(float4 uv,float4 tx,float4 ty,MaterialExtras extra,SubstrateSamples samples) {
    MaterialFilm film=(MaterialFilm)0;
    film.ior=1.5;
    if ((materialFeatures&4u)==0 || extra.flags==0) return film;
    float4 a=materialFactors(extra,2);
    float4 b=materialFactors(extra,3);
    uint4 samplers=nativeDirectory[extra.first+8];
    film.ior=sampledIndex(extra,uv,tx,ty,false);
    if ((materialFeatures&8u)!=0 && a.z>0) {
        float4 amount=nativeChannel(extra,5,uv,tx,ty,samplers.x,false);
        film.coat=a.z*layerValue(amount,samplers.x,amount.r);
        // A specular-glossiness map uses sRGB. Only a linear packed
        // metallic-roughness map can supply the standard green channel.
        float roughness=samples.roughness;
        [branch] if ((extra.flags&4u)!=0 ||
                     !sharedCoatSample(extra,nativeMap(extra,6),1,samplers.y,extra.sampling.y&4095u)) {
            float4 finish=nativeChannel(extra,6,uv,tx,ty,samplers.y,false);
            roughness=layerValue(finish,samplers.y,finish.g);
        }
        film.roughness=scaledValue(a.w*roughness,samplers.y);
        film.normalFlags=samplers.z;
        uint normal=nativeMap(extra,7);
        film.hasNormal=normal!=0;
        if (film.hasNormal) {
            float3 direction=samples.normal;
            [branch] if (!sharedCoatSample(extra,normal,2,samplers.z,extra.sampling.z))
                direction=nativeChannel(extra,7,uv,tx,ty,samplers.z,false).rgb;
            film.normal=nativeNormal(direction,b.x);
        }
    }
    if (b.y>0) {
        float4 through=nativeChannel(extra,8,uv,tx,ty,samplers.w,false);
        film.transmission=b.y*layerValue(through,samplers.w,through.r);
        film.throughTint=transmissionFilter(extra,uv,tx,ty,false);
    }
    return film;
}
