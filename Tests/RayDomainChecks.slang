#include "RayDomain.slang"
#include "TextureSampling.slang"

RWStructuredBuffer<float4> output;

[shader("compute")]
[numthreads(1,1,1)]
void checkCS(uint3 id : SV_DispatchThreadID) {
    uint index = id.x * 2;
    float4 a = output[index], b = output[index+1];
    if (id.y == 1) {
        float fraction;
        uint2 pair = nativeAxis(a.x,uint(a.y),uint(a.z),fraction);
        float ignored;
        uint nearest = nativeAxis(a.x,uint(a.y),uint(a.z),ignored,true).x;
        output[index] = float4(float2(pair),fraction,float(nearest));
        output[index+1] = float4(samplerAxis(a.x,uint(a.y),a.z,true),
                                 samplerAxis(a.x,uint(a.y),a.z,false),0,0);
        return;
    }
    if (id.y == 2) {
        NativeFootprint f = nativeFootprint(uint2(b.xy),uint(b.z),a.xy,a.zw,uint(b.w));
        output[index] = float4(f.lod,float(f.taps),float(f.levels),f.point ? 1 : 0);
        output[index+1] = float4(f.stepUV,0,0);
        return;
    }
    if (id.y == 3) {
        float3 gu, gv;
        rayPlaneGradients(a.xyz,b.xyz,gu,gv);
        output[index] = float4(gu,0);
        output[index+1] = float4(gv,0);
        return;
    }
    output[index] = float4(rayPlaneNormal(a.xyz,b.xyz,id.y==4),usableRay(a.xyz,b.xyz,a.w,b.w) ? 1 : 0);
}
