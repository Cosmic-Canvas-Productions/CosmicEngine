#pragma once

// Wrap before converting to an integer, including when a transformed
// coordinate has overflowed. Infinite clamp reaches its signed edge.
// Beyond floating-point range a periodic coordinate has no fractional
// bits left. Keep the sample on the seam and inside this image.
float samplerCoordinate(float uv,uint edge) {
    uint encoding=asuint(uv);
    if ((encoding&0x7fffffffu)>=0x7f800000u)
        uv=edge==1 && encoding==0x7f800000u ? 1.f : 0.f;
    // Keep negative repeat coordinates negative until the integer wrap.
    // Adding a period in floating point can round up to the next texel.
    if (edge==0) uv=uv<0 ? -frac(-uv) : frac(uv);
    else if (edge==2) {
        // Fold the positive period directly. Subtracting a small UV from
        // one and back can round a nearest sample across a texel boundary.
        float period=frac(abs(uv)*.5)*2;
        uv=min(period,2-period);
    }
    return edge==0 ? uv : saturate(uv);
}

uint2 nativeAxis(float uv, uint edge, uint extent, out float fraction, bool point=false) {
    // Nearest uses the containing texel. Linear taps straddle its center.
    // The distinction matters just below zero where subtracting half a
    // texel would otherwise round a negative coordinate to the seam.
    float folded=samplerCoordinate(uv,edge);
    float p=folded*extent-(point ? 0.f : .5f);
    fraction=frac(p);
    int a=int(floor(p));
    // Only a product rounded onto an integer can cross a nearest boundary.
    // Power-of-two scaling is exact. For other widths, compare the product
    // of the significands with the rounded value in the input's units.
    // Their tiny signed difference fits in 32 bits even when both wrap.
    if (point && p!=0 && p==float(a) && (extent&(extent-1u))!=0) {
        uint x=asuint(abs(folded)), y=asuint(abs(p));
        uint exact=((x&0x7fffffu)|0x800000u)*extent;
        uint rounded=((y&0x7fffffu)|0x800000u)<<((y>>23)-(x>>23));
        int residual=int(exact-rounded);
        if (p>0 ? residual<0 : residual>0) --a;
    }
    if (edge==0 && a<0) a+=int(extent);
    if (edge==0)
        return uint2(a<0 ? extent-1 : uint(a),a+1>=int(extent) ? 0u : uint(a+1));
    return uint2(clamp(int2(a,a+1),int2(0),int2(extent-1)));
}

// Resident and streamed mip levels use a repeat sampler. Center a
// nearest read on the exact native texel. Keep a linear repeat's signed
// coordinate so the hardware can interpolate across either seam.
float samplerAxis(float x,uint edge,float side,bool point) {
    if (point) {
        float weight;
        uint index=nativeAxis(x,edge,uint(side),weight,true).x;
        return (float(index)+.5)/side;
    }
    x=samplerCoordinate(x,edge);
    return edge==0 ? x : clamp(x,.5/side,1-.5/side);
}

struct NativeFootprint {
    float2 stepUV;
    float lod;
    uint taps, levels;
    bool point;
};

NativeFootprint nativeFootprint(uint2 size, uint mipCount, float2 tx, float2 ty, uint bits) {
    NativeFootprint f;
    f.taps=1;
    f.stepUV=0;
    uint filter=(bits>>5)&7u;
    bool baseOnly=filter==1 || filter==2;
    float2 dx=tx*float2(size), dy=ty*float2(size);
    float2 len=float2(dot(dx,dx),dot(dy,dy));
    // Squared gradients can overflow even with finite authored UVs.
    // Even divided over eight taps, that footprint exceeds the complete
    // mip chain. Every tap hits the same 1x1 texel. Explicit non-mip
    // filters retain level zero. Check bits before any float-to-uint
    // conversion so a NaN cannot become a loop bound or a mip index.
    if (any(asuint(len)>=0x7f800000u)) {
        f.point=(filter&1u)!=0;
        f.lod=baseOnly ? 0.f : float(mipCount-1);
        f.levels=1;
        return f;
    }
    float major=sqrt(max(len.x,len.y));
    if ((bits&255u)==0 && major>1) {
        float minor=max(1,abs(dx.x*dy.y-dx.y*dy.x)/major);
        f.taps=uint(clamp(ceil(major/minor),1,8));
        f.stepUV=(len.x>len.y ? tx : ty)/float(f.taps);
    }
    f.point=major<=1 ? (bits&16u)!=0 : (filter&1u)!=0;
    f.lod=baseOnly ? 0 : clamp(log2(max(1,major/float(f.taps))),0,float(mipCount-1));
    if (filter==3 || filter==4) f.lod=floor(f.lod+.5);
    f.levels=frac(f.lod)>0 && uint(f.lod)+1<mipCount ? 2u : 1u;
    return f;
}
