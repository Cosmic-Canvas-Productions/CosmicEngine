// Instances with a singular basis cannot transform a ray into mesh space.
// Project indexed corners in source order so the hardware BLAS can use an
// identity transform and return the original triangle ID and barycentrics.
struct RayProjection {
    float4 x,y,z;
    float* vertices;
    uint* indices;
    float* positions;
    uint count;
    uint stride;
};
[[vk::push_constant]] ConstantBuffer<RayProjection> projection;

[shader("compute")]
[numthreads(64,1,1)]
void projectRayCS(uint3 id : SV_DispatchThreadID) {
    if (id.x>=projection.count) return;
    uint i=projection.indices[id.x]*projection.stride;
    float4 p=float4(projection.vertices[i],projection.vertices[i+1],projection.vertices[i+2],1);
    projection.positions[id.x*3]=dot(p,projection.x);
    projection.positions[id.x*3+1]=dot(p,projection.y);
    projection.positions[id.x*3+2]=dot(p,projection.z);
}
