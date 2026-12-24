// The bind tail can also hold previous positions. Each
// workgroup owns up to 64 disjoint vertices of one primitive. A dispatch
// covers a run of adjacent sections with the same update requirements.
struct SkinRange {
    uint bindOffset, previousOffset, firstGroup, groups, historyOnly;
    uint stride, normalOffset, initialize;
};
struct Joint {
    float4 x, y, z;
};
[[vk::push_constant]] ConstantBuffer<SkinRange> range;
[[vk::binding(0,0)]] RWByteAddressBuffer vertices;
[[vk::binding(1,0)]] StructuredBuffer<uint4> influences;
[[vk::binding(2,0)]] StructuredBuffer<Joint> transforms;
[[vk::binding(3,0)]] StructuredBuffer<uint4> tasks;

Joint blended(uint4 packed, uint firstJoint) {
    uint4 joints = uint4(packed.x & 65535u, packed.x >> 16, packed.y & 65535u, packed.y >> 16);
    uint3 weights = uint3(packed.z >> 16, packed.w & 65535u, packed.w >> 16);
    Joint base = transforms[firstJoint + joints.x];
    Joint m = base;
    [unroll] for (uint j = 0; j < 3; ++j) {
        if (weights[j] != 0u) {
            Joint other = transforms[firstJoint + joints[j+1]];
            float w = float(weights[j]) * (1.0 / 65535.0);
            m.x += w * (other.x - base.x);
            m.y += w * (other.y - base.y);
            m.z += w * (other.z - base.z);
        }
    }
    return m;
}

float3 mapVector(Joint m, float4 p) {
    return float3(dot(m.x,p),dot(m.y,p),dot(m.z,p));
}

float3 transformNormal(Joint m, float3 n) {
    float3 a = m.x.xyz, b = m.y.xyz, c = m.z.xyz;
    float3 dx = cross(b,c);
    float3 v = float3(dot(dx,n),dot(cross(c,a),n),dot(cross(a,b),n));
    if (dot(a,dx)<0) v = -v;
    float l2 = dot(v,v);
    if (!(l2 > 1e-20 && isfinite(l2))) {
        v = mapVector(m,float4(n,0));
        l2 = dot(v,v);
    }
    return l2 > 1e-20 && isfinite(l2) ? v * rsqrt(l2) : normalize(n);
}

[shader("compute")]
[numthreads(64,1,1)]
void skinCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    uint i = group.x + 1024u * group.y;
    if (i >= range.groups) return;
    uint4 task = tasks[range.firstGroup+i];
    if (lane >= task.w) return;
    uint index = task.x + lane;
    uint address = 40u * index;
    uint source = range.stride * index + range.bindOffset;
    uint3 previous = vertices.Load3(address);
    vertices.Store3(range.stride * index + range.previousOffset, previous);
    // On the first pose each lane owns both its original vertex and
    // its tail slots, including rigid gaps and parked sections.
    if (range.initialize != 0) {
        vertices.Store3(source, previous);
        vertices.Store3(source + range.normalOffset, vertices.Load3(address+12u));
    }
    // Copy-only tasks cover rigid holes and direct pose uploads in the
    // compact layout. Keep their live positions and normals unchanged.
    if (task.y == 0xffffffffu || range.historyOnly != 0) return;
    float3 p = asfloat(vertices.Load3(source));
    float3 n = asfloat(vertices.Load3(source + range.normalOffset));
    Joint m = blended(influences[task.y + lane],task.z);
    if (any(m.x != float4(1,0,0,0)) || any(m.y != float4(0,1,0,0)) || any(m.z != float4(0,0,1,0))) {
        p = mapVector(m,float4(p,1));
        n = transformNormal(m,n);
    }
    vertices.Store3(address,asuint(p));
    vertices.Store3(address+12u,asuint(n));
}
