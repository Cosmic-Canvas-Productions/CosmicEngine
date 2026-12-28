#include "Standard.slang"
#include "Deferred.slang"

// An empty binding guarantees zero depth across the whole raster. There
// is no neighboring silhouette to clamp the temporally averaged sun disk.
[shader("fragment")]
float4 backgroundPS(float2 uv : TEXCOORD0) : SV_Target {
    if (camera.debug != 0) return float4(0,0,0,1);
    return skyRadiance(uv,camera.texel,object.viewProjection,object.eyeTime.xyz);
}

// Use the original coverage raster, including cutouts. Match lightingPS's
// axial depth reconstruction for reversed perspective and parallel cameras.
[shader("fragment")]
float4 depthPS(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float depth = sceneDepth.Load(int3(int2(position.xy),0));
    if (depth == 0.0) return float4(0,0,0,1);
    float4 h = mul(camera.inverseViewProjection, float4(uv * 2.0 - 1.0, depth, 1.0));
    float axialDepth = parallelCamera() ? lerp(grid[0].cameraClip.y,grid[0].cameraClip.x,depth) : rcp(h.w);
    return float4(float3(displayedDepth(axialDepth)),1);
}
