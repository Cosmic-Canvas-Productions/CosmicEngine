#pragma once
// Column-major storage layout of cosmic::InstanceData, 240 bytes per record.
struct InstanceData {
    float4x4 world;
    float4x4 previous;
    float4x4 normal;
    float4 lower;
    float4 upper;
    uint4 identity; // slot, generation, mesh, live
};
