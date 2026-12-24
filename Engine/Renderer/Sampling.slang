#pragma once

// The unoccluded mesh-light diagnostic must launch the same
// directions from the same origin as the visibility path.
float3 rayStart(float3 p, float3 face) {
    // Per-axis minima together give at least a .6 mm offset along
    // a unit face. An unrelated large coordinate cannot push the
    // launch point across a thin gap on a perpendicular axis.
    const float epsilon = 1.1920929e-7;
    return p + face*(.0006+4*epsilon*abs(p));
}

float sampleRotation(float2 pixel) {
    return frac(52.982137 * frac(dot(floor(pixel), float2(0.06711056, 0.00583715))));
}

float3 tangentAxis(float3 n) {
    // Parallel transport from a diagonal pole. A world-up cross product
    // spins the sample pattern rapidly on nearly horizontal surfaces.
    const float3 pole = float3(0.57735026919);
    const float3 base = float3(0.70710678119, -0.70710678119, 0);
    float3 h = pole + n;
    float h2 = dot(h, h);
    float3 tangent = h2 > 1e-6 ? base - (2 * dot(base, h) / h2) * h : base;
    return normalize(tangent - n * dot(tangent, n));
}

uint hash32(uint x) {
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return x ^ (x >> 16);
}

// In this representation bit zero selects the half interval. Each additional
// bit permutes its two children based on the parent prefix and the seed.
// Odd products, additions and left shifts preserve the binary stratification.
float scrambledCoordinate(uint x, uint seed) {
    x ^= x << 13;
    x *= 0x9e3779b9u;
    x ^= x << 7;
    x += seed;
    x *= (seed >> 12) | 1u;
    x ^= x << 5;
    x *= 0x85ebca6bu;
    return float(reversebits(x) >> 8) * (1.0 / 16777216.0);
}

struct SampleSequence {
    uint index, stream;
};

SampleSequence sequenceAt(uint2 pixel, uint index, uint seed) {
    SampleSequence rng = {index, hash32(pixel.x ^ (pixel.y * 0x9e3779b9u) ^ hash32(seed))};
    return rng;
}

void advancePairs(inout SampleSequence rng, uint count) {
    rng.stream += count * 0x9e3779b9u;
}

float2 nextPair(inout SampleSequence rng) {
    advancePairs(rng,1);
    uint key = hash32(rng.stream);
    // Upper-triangular permutation of the index inside every power-of-two
    // block. Independent pairs need distinct permutations to decorrelate
    // e.g. lens and pixel dimensions.
    uint x = rng.index;
    x ^= (x >> 1) & key;
    x ^= (x >> 2) & (key >> 5);
    x ^= (x >> 4) & (key >> 10);
    x ^= (x >> 8) & (key >> 15);
    // Second Sobol dimension. Apply Pascal's triangle modulo 2 in five steps.
    uint y = x;
    y ^= (y & 0xaaaaaaaau) >> 1;
    y ^= (y & 0xccccccccu) >> 2;
    y ^= (y & 0xf0f0f0f0u) >> 4;
    y ^= (y & 0xff00ff00u) >> 8;
    y ^= y >> 16;
    return float2(scrambledCoordinate(x, hash32(key)), scrambledCoordinate(y, hash32(key + 1u)));
}

float2 sampleDisk(float2 u) {
    float angle = 6.283185307 * u.y;
    return sqrt(u.x) * float2(cos(angle), sin(angle));
}

float3 localToWorld(float3 n, float3 t, float3 v) {
    return t * v.x + cross(n, t) * v.y + n * v.z;
}

float3 cosineDirection(float3 n, float2 u) {
    return localToWorld(n, tangentAxis(n), float3(sampleDisk(u), sqrt(1 - u.x)));
}

// Uniform solid angle subtended by a sphere. 'cap' is 1 - cos(theta_max).
// Keep the small angle in the product to avoid cancellation for the sun.
float3 capDirection(float3 axis, float cap, float2 u) {
    float oneMinusZ = cap * u.x;
    float angle = 6.283185307 * u.y;
    float2 xy = float2(cos(angle), sin(angle)) * sqrt(oneMinusZ * (2 - oneMinusZ));
    return localToWorld(axis, tangentAxis(axis), float3(xy, 1 - oneMinusZ));
}
