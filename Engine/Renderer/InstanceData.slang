#pragma once
// Column-major storage layout of cosmic::InstanceData, 240 bytes per record.
struct InstanceData {
    float4x4 world;
    float4x4 previous;
    float4x4 normal;
    float4 lower; // w < 0 for a reflected local pose
    float4 upper; // w = use current local vertices until this instance sees another pose
    uint4 identity; // slot, generation, mesh, live
};

// Match the CPU skin frame. Normalize each source axis independently
// when the triple product of a valid transform overflows or underflows.
float3 frameScale(float3 a,float3 b,float3 c) {
    return max(1.17549435e-38,max(abs(a),max(abs(b),abs(c))));
}

bool reflectedFrame(float3 a,float3 b,float3 c) {
    float d=dot(a,cross(b,c));
    if (isfinite(d) && abs(d)>=1.17549435e-38) return d<0;
    float3 s=frameScale(a,b,c);
    return dot(a/s,cross(b/s,c/s))<0;
}

// Mirrors InstanceData::projected() and SkinTransform::normal(). A
// cofactor matrix transports the surviving area of a collapsed mesh.
// A normal with no such component uses its forward direction instead.
bool projectedInstance(InstanceData objectData) {
    return objectData.normal[3][3]!=1;
}

// A tiny invertible placement can need world-space ray geometry.
bool instanceHasInverse(InstanceData objectData) {
    return objectData.normal[3][3]>0;
}

float3 frameDirection(float3 value) {
    float scale=max(abs(value.x),max(abs(value.y),abs(value.z)));
    return scale>0 && isfinite(scale) ? value/scale : value;
}

// Normalize small or large physical units without squaring away
// their magnitude first. Ordinary vectors keep their fast path.
float3 frameNormal(float3 value) {
    float length2=dot(value,value);
    if (!(length2>1e-20 && isfinite(length2))) value=frameDirection(value);
    return normalize(value);
}

float3 instanceNormal(InstanceData objectData,float3 authored) {
    float3 value=mul(objectData.normal,float4(authored,0)).xyz;
    if (!instanceHasInverse(objectData)) {
        float length2=dot(value,value);
        if (!(length2>1e-20 && isfinite(length2))) {
            value=mul(objectData.world,float4(authored,0)).xyz;
            length2=dot(value,value);
            if (!(length2>1e-20 && isfinite(length2))) value=authored;
        }
    }
    return frameNormal(value);
}
