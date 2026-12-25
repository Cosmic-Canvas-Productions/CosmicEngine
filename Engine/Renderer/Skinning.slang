#include "InstanceData.slang"

// The bind tail can also hold previous positions. Each
// workgroup owns up to 64 disjoint vertices of one primitive. A dispatch
// covers a run of adjacent sections with the same update requirements.
struct SkinRange {
    uint bindOffset, previousOffset, firstGroup, groups, historyOnly;
    uint stride, normalOffset, initialize, firstTangent;
};
struct Joint {
    float4 x, y, z;
};
[[vk::push_constant]] ConstantBuffer<SkinRange> range;
[[vk::binding(0,0)]] RWByteAddressBuffer vertices;
[[vk::binding(1,0)]] StructuredBuffer<uint4> influences;
[[vk::binding(2,0)]] StructuredBuffer<Joint> transforms;
[[vk::binding(3,0)]] StructuredBuffer<uint4> tasks;
[[vk::binding(4,0)]] RWStructuredBuffer<uint4> attributes;

uint2 skinElement(uint index) {
    uint4 pair = influences[index >> 1];
    return (index & 1u) == 0 ? pair.xy : pair.zw;
}

Joint blended(uint4 packed, uint firstJoint) {
    // All-zero UNORM weights are reserved for a variable-length range.
    // These are static mesh data. A pose update still only uploads joints.
    if ((packed.z | packed.w) == 0u) {
        Joint reference = transforms[firstJoint + skinElement(packed.x).x];
        Joint result = reference;
        for (uint i = 1u; i < packed.y; ++i) {
            uint2 item = skinElement(packed.x + i);
            Joint joint = transforms[firstJoint + item.x];
            float weight = asfloat(item.y);
            result.x += weight * (joint.x - reference.x);
            result.y += weight * (joint.y - reference.y);
            result.z += weight * (joint.z - reference.z);
        }
        return result;
    }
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
float largestComponent(float3 v) {
    v=abs(v);
    return max(v.x,max(v.y,v.z));
}

float3 areaDirection(float3 a,float3 b,float3 c,float3 n) {
    float3 dx=cross(b,c);
    float3 v=float3(dot(dx,n),dot(cross(c,a),n),dot(cross(a,b),n));
    return reflectedFrame(a,b,c) ? -v : v;
}

// Match SkinTransform::normal even when the authored area is too small
// for a floating-point squared length.
float3 transformNormal(Joint m, float3 n) {
    float3 a=m.x.xyz, b=m.y.xyz, c=m.z.xyz;
    float3 v=areaDirection(a,b,c,n);
    float l2=dot(v,v);
    if (l2>1e-20 && isfinite(l2)) return v*rsqrt(l2);
    float magnitude=largestComponent(v);
    if (!(magnitude>=1.17549435e-38 && all(isfinite(v)))) {
        float3 scale=frameScale(a,b,c);
        float3 scaled=n/scale;
        float weight=largestComponent(scaled);
        v=areaDirection(a/scale,b/scale,c/scale,weight>0 ? scaled/weight : n);
        magnitude=largestComponent(v);
        if (!(magnitude>0)) {
            v=mapVector(m,float4(n,0));
            magnitude=largestComponent(v);
        }
    }
    return magnitude>0 && all(isfinite(v)) ? normalize(v/magnitude) : normalize(n);
}

float4 multiplyRotation(float4 a,float4 b) {
    return float4(a.xyz*b.w+a.w*b.xyz+cross(a.xyz,b.xyz),a.w*b.w-dot(a.xyz,b.xyz));
}

Joint dualBlend(uint4 packed) {
    float4 rotation=0,dual=0;
    float3 scale=0;
    float total=0;
    Joint affine;
    affine.x=affine.y=affine.z=0;
    float fraction=asfloat(packed.w);
    for (uint i=0;i<packed.y;++i) {
        uint2 item=skinElement(packed.x+i);
        // CPU and GPU must pick the same quaternion hemisphere even
        // at a relative half turn. The upload contains one signed frame
        // per distinct (first influence, joint) pair in the section.
        Joint frame=transforms[item.x];
        float w=asfloat(item.y);
        rotation+=frame.x*w;
        dual+=frame.y*w;
        scale+=frame.z.xyz*w;
        total+=w;
        if (fraction<1) {
            Joint m=transforms[asuint(frame.z.w)];
            affine.x+=m.x*w;
            affine.y+=m.y*w;
            affine.z+=m.z*w;
        }
    }

    float norm2=dot(rotation,rotation);
    float3 p=multiplyRotation(dual,float4(-rotation.xyz,rotation.w)).xyz*(2/norm2);
    float4 q=rotation*rsqrt(norm2);
    float4 x=q*(2*q.x),y=q*(2*q.y),z=q*(2*q.z);
    scale/=total;
    Joint result;
    result.x=float4(float3(1-y.y-z.z,x.y-z.w,x.z+y.w)*scale,p.x);
    result.y=float4(float3(x.y+z.w,1-x.x-z.z,y.z-x.w)*scale,p.y);
    result.z=float4(float3(x.z-y.w,y.z+x.w,1-x.x-y.y)*scale,p.z);
    if (fraction<1) {
        float linearWeight=(1-fraction)/total;
        result.x=result.x*fraction+affine.x*linearWeight;
        result.y=result.y*fraction+affine.y*linearWeight;
        result.z=result.z*fraction+affine.z*linearWeight;
    }
    return result;
}

void skinVertex(uint3 group,uint lane,bool allowDual) {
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
    uint4 packed=influences[task.y + lane];
    Joint m;
    if (allowDual && packed.z==0xffffffffu) m=dualBlend(packed);
    else m=blended(packed,task.z);
    bool changed = any(m.x != float4(1,0,0,0)) || any(m.y != float4(0,1,0,0)) || any(m.z != float4(0,0,1,0));
    if (changed) {
        p = mapVector(m,float4(p,1));
        n = transformNormal(m,n);
    }
    if (range.firstTangent != 0u) {
        float4 tangent = asfloat(influences[range.firstTangent + task.y + lane]);
        if (tangent.w != 0) {
            uint4 header = attributes[0];
            if (header.y != 0u && index < header.w) {
                uint base = attributes[header.y + index / 128u][(index / 32u) % 4u];
                if (base != 0u) {
                    if (changed) {
                        float3 t = mapVector(m,float4(tangent.xyz,0));
                        float scale = max(abs(t.x),max(abs(t.y),abs(t.z)));
                        t = scale > 0 && isfinite(scale) ? t / scale : float3(0);
                        t -= n * (dot(n,t) / dot(n,n));
                        float len = dot(t,t);
                        if (reflectedFrame(m.x.xyz,m.y.xyz,m.z.xyz)) tangent.w = -tangent.w;
                        tangent = len > 1e-20 && isfinite(len) ? float4(t*rsqrt(len),tangent.w) : float4(0);
                    }
                    attributes[base + index % 32u] = asuint(tangent);
                }
            }
        }
    }
    vertices.Store3(address,asuint(p));
    vertices.Store3(address+12u,asuint(n));
}

// Keep the ordinary skin pipeline free of the extra instructions and
// register pressure when the entire layout uses linear skinning.
[shader("compute")]
[numthreads(64,1,1)]
void skinCS(uint3 group : SV_GroupID,uint lane : SV_GroupIndex) {
    skinVertex(group,lane,false);
}
[shader("compute")]
[numthreads(64,1,1)]
void skinDualCS(uint3 group : SV_GroupID,uint lane : SV_GroupIndex) {
    skinVertex(group,lane,true);
}
