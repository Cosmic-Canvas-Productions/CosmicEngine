#pragma once

// The immutable card atlas contains page tables and barycentric sample
// locations. Radiance and material captures are separate per-instance arrays.
struct SurfaceSample {
    float3 position;
    uint normals; // octahedral face and shading normals, 8 bits per component
    uint2 light; // unsigned E8M8 outgoing RGB, roughness and solar visibility
    uint specular; // F0 or transmitted sheet energy, 10 bits per component
    uint diffuse; // linear diffuse reflectance, 10 bits per component
};
[[vk::binding(3,3)]] StructuredBuffer<uint> cards;
[[vk::binding(4,3)]] StructuredBuffer<uint4> cardMap;
// Capture also owns a packed uint per texel after the surface array for
// scenes with deforming meshes. It holds a source mask on static charts
// and lamp history on posed charts. The hardware selector can append
// one visibility word per receiver. Rigid scenes can instead keep a
// 16-byte irradiance and RNG checkpoint per receiver. Other passes
// see the same 32-byte records regardless of the optional tail.
static const uint movingCard = 0x80000000u;
// The high bit of the receiver base flags newly shown geometry during
// a local motion update. The mapping may be reused on stationary frames.
static const uint freshCard = 0x80000000u;
uint receiverBase(uint4 map) { return map.z & ~freshCard; }
#ifdef COSMIC_CAPTURE_CARDS
[[vk::binding(5,3)]] RWByteAddressBuffer captureBuffer;
void writeSurface(uint address, SurfaceSample value) {
    captureBuffer.Store4(address*32,uint4(asuint(value.position),value.normals));
    captureBuffer.Store4(address*32+16,uint4(value.light,value.specular,value.diffuse));
}
SurfaceSample readSurface(uint address) {
    uint4 a = captureBuffer.Load4(address*32), b = captureBuffer.Load4(address*32+16);
    SurfaceSample result = {asfloat(a.xyz),a.w,b.xy,b.z,b.w};
    return result;
}
bool variableOccluder(uint packet) {
    // Independent of residency. Only the x word signals a missing chart.
    return (cardMap[packet].y & movingCard) != 0;
}
#else
[[vk::binding(5,3)]] StructuredBuffer<SurfaceSample> surfaceSamples;
SurfaceSample readSurface(uint address) { return surfaceSamples[address]; }
#endif
// Keep direct transport in the current surface attributes. A separate
// running estimate stores stochastic indirect radiance. Its sequence
// index advances only on a real update, independent of dispatch cadence.
struct BounceHistory {
    float3 rgb;
    uint samples; // 24-bit sample ordinal, 8-bit effective count
};
#ifdef COSMIC_UPDATE_CARDS
[[vk::binding(6,3)]] StructuredBuffer<BounceHistory> outgoing;
[[vk::binding(7,3)]] RWStructuredBuffer<BounceHistory> updated;
#else
[[vk::binding(7,3)]] StructuredBuffer<BounceHistory> outgoing;
#endif

static const uint invalidCard = 0xffffffffu;
static const uint uncoveredTexel = 0x80000000u; // bit above the 30-bit diffuse payload
uint packCardNormal(float3 n) {
    uint2 xy = uint2(round(saturate(encodeNormal(n) * 0.5 + 0.5) * 255));
    return xy.x | (xy.y << 8);
}
float3 cardNormal(uint packed) {
    return decodeNormal(float2(uint2(packed, packed >> 8) & 255) * (2.0 / 255.0) - 1);
}
uint packDiffuse(float3 albedo) {
    uint3 c = uint3(round(saturate(albedo) * 1023));
    return c.x | (c.y << 10) | (c.z << 20);
}
float3 unpackDiffuse(uint value) {
    return float3(uint3(value, value >> 10, value >> 20) & 1023) * (1.0 / 1023.0);
}

uint2 packLighting(float3 direct, float rough, float sunTerm) {
    // Nonnegative truncated floats keep the FP32 exponent range. Rounding
    // and packing use only baseline 32-bit shader instructions.
    uint3 code = (asuint(clamp(direct, 0, 1e30)) + 0x4000u) >> 15;
    uint r = uint(round(saturate(rough) * 255));
    uint s = uint(round(saturate(sunTerm) * 255));
    return uint2(code.x | (code.y << 16), code.z | (r << 16) | (s << 24));
}
static const uint sheetBit = 0x40000000u;
bool sheetCard(SurfaceSample texel) { return skipSheets == 0 && (texel.diffuse & sheetBit) != 0; }

float3 fixedLighting(SurfaceSample texel) {
    return asfloat((uint3(texel.light.x, texel.light.x >> 16, texel.light.y) & 0xffffu) << 15);
}

// Keep lamp irradiance separate when either the sun direction or the
// cloud transmittance varies. A wind-only frame reuses solar visibility.
float3 cardSun(SurfaceSample texel) {
    float cosine = sunCosine(dot(cardNormal(texel.normals >> 16), solarAxis()));
    float visibility = float(texel.light.y >> 24) / 255;
    return solarTint() * (grid[0].photometry.x * cosine * visibility / pi);
}

// Ordinary texels store reflected direct light. Paired textile texels
// store incident irradiance / pi, one hemisphere per texel. Combine
// both without tracing either side's light visibility twice.
float3 cardLighting(SurfaceSample texel, uint address, out float3 sun) {
    float3 fixed = fixedLighting(texel);
    sun = variableSun() ? cardSun(texel) : float3(0);
    float3 rho = unpackDiffuse(texel.diffuse);
    if (sheetCard(texel)) {
        uint other = (texel.specular & sheetBit) != 0 ? address-1 : address+1;
        SurfaceSample opposite = readSurface(other);
        float3 transmitted = unpackDiffuse(texel.specular);
        fixed = fixed*rho + fixedLighting(opposite)*transmitted;
        if (variableSun()) sun = sun*rho + cardSun(opposite)*transmitted;
    } else sun *= rho;
    return fixed;
}

float3 directLighting(SurfaceSample texel, uint address) {
    float3 sun;
    float3 light = cardLighting(texel,address,sun);
    if (variableSun()) light += sun*weatherTransmission(texel.position);
    return light;
}

float cardRoughness(SurfaceSample texel) {
    return float((texel.light.y >> 16) & 255) * (1.0 / 255.0);
}

// Preserve the view dependence of direct solar reflection when evaluating
// the cache along an arbitrary bounce direction. Limit the lobe bandwidth
// to the finite capture footprint to avoid isolated caustic spikes.
float3 solarReflection(float3 n, float3 f0, float roughness, float3 direction, float visible) {
    if (visible <= 0) return 0;
    SurfaceBRDF b = (SurfaceBRDF)0;
    b.v = -direction;
    b.n = n;
    b.nv = saturate(dot(b.n,b.v));
    if (b.nv < 0.0001) return 0;
    b.diffuse = 0;
    b.f0 = f0;
    float r = max(0.35, roughness);
    b.alphaSquared = r*r*r*r;
    return evaluateSingle(b,solarAxis(),sourceCap()) * solarTint() * (grid[0].photometry.x * visible);
}

float3 cacheSolarReflection(SurfaceSample texel, float3 direction) {
    float visible = float(texel.light.y >> 24) / 255;
    if (visible <= 0 || sheetCard(texel)) return 0;
    if (variableSun()) visible *= weatherTransmission(texel.position);
    return solarReflection(cardNormal(texel.normals >> 16),unpackDiffuse(texel.specular),
                           cardRoughness(texel),direction,visible);
}

// The GPU upload can append a depth index to selected charts. Addresses
// in the byte-addressable buffer take at most 30 bits. Preserve the high
// bits until the point of use so raw custom atlases remain valid.
static const uint indexedLayers = 0x80000000u;
static const uint narrowLayers = 0x40000000u;
static const uint chartAddress = 0x3fffffffu;

uint cardSlot(uint tagged, int2 cell) {
    uint projection = tagged & chartAddress;
    int2 origin = int2(cards[projection], cards[projection+1]);
    uint2 size = uint2(cards[projection+2], cards[projection+3]);
    uint2 uv = uint2(cell - origin);
    uint2 tile = uv >> 3;
    if (any(tile >= size)) return 0;
    uint page = cards[cards[projection+4] + tile.y * size.x + tile.x];
    return page == 0 ? 0 : cards[page + (uv.y & 7) * 8 + (uv.x & 7)];
}

bool depthTable(uint projection, uint slot) {
    return (projection & indexedLayers) != 0 && slot != 0 && slot < 0x01000000u;
}

uint cardLayers(uint projection, int2 cell) {
    uint slot = cardSlot(projection,cell);
    if (depthTable(projection,slot)) return cards[slot*4u];
    return slot;
}

// Project a ray attachment back through the same triangle into the
// immutable card atlas. Plane tests and lighting stay in the posed frame.
float3 cardPoint(RayContact hit, uint address, float3 local) {
    if ((address & movingCard) == 0) return local;
    uint first = drawPackets[hit.packet].x + hit.triangle * 3;
    float3 a = vertexPosition(bindIndex(indexStream[first]));
    float3 b = vertexPosition(bindIndex(indexStream[first+1]));
    float3 c = vertexPosition(bindIndex(indexStream[first+2]));
    return a + hit.barycentric.x*(b-a) + hit.barycentric.y*(c-a);
}

void tryLayer(uint offset, uint4 map, bool paired, float3 direction, float3x3 world, float3x3 inverse,
              float3 p, float density, inout float cost, inout uint closest) {
    uint address = receiverBase(map) + (paired ? offset*2 : offset);
    SurfaceSample candidate = readSurface(address);
    if ((candidate.diffuse & uncoveredTexel) != 0) return;
    float3 face = cardNormal(candidate.normals);
    if (dot(face, direction) > 0) {
        if (!paired) return;
        // Position and plane are shared. The reverse side has its own
        // shading normal, visibility, direct and indirect radiance.
        ++address;
    }
    float3 localFace = normalize(mul(face, world));
    float3 delta = mul(inverse, candidate.position - p) * density;
    float plane = abs(dot(delta, localFace));
    if (plane > 0.25 || dot(delta, delta) > 4) return;
    float distance = plane + 0.05 * dot(delta,delta);
    if (distance < cost) {
        closest = address;
        cost = distance;
    }
}

// Reject the back of a wall and any point too far from the captured tangent
// plane. A miss triggers explicit shading instead of a sample from the wrong
// room. Distances are in local texels so nonuniform instance scale is safe.
uint findCard(RayContact hit, float3 p, float3 direction) {
    uint4 map = cardMap[hit.packet];
    if (map.x == invalidCard) return invalidCard;
    uint axisBits = cards[(map.x & chartAddress) + 15 + hit.triangle / 16];
    uint axis = (axisBits >> ((hit.triangle & 15) * 2)) & 3;
    uint projection = map.x + axis * 5;
    InstanceData instance = instances[drawPackets[hit.packet].y];
    float3 center = mul(instance.world, float4(0,0,0,1)).xyz;
    float3x3 inverse = transpose((float3x3)instance.normal);
    bool paired = (opaqueQueries == 0 || skipSheets == 0) && asfloat(map.w) < 0;
    float density = abs(asfloat(map.w));
    float3 local = cardPoint(hit,map.y,mul(inverse,p-center))*density;
    float2 uv = axis == 0 ? local.yz : axis == 1 ? local.zx : local.xy;
    uint list = cardSlot(projection,int2(floor(uv)));
    uint maskStart = 0;
    if (depthTable(projection,list)) {
        uint table = list*4u;
        list = cards[table];
        // Posed, paired and poorly conditioned instances keep the full
        // list. Otherwise test just the layers overlapping the attachment.
        if ((projection & narrowLayers) != 0) {
            uint meta = cards[table+1u];
            uint bins = meta & 1023u;
            int base = int(meta)>>10;
            if ((cards[table+2u] & 65535u) == 0) {
                // A leading empty span marks the bit masks after
                // the coarse table. Each original bin covers two rows.
                uint rows = 2u*(bins-1u);
                uint bin = uint(int(floor(local[axis]*0.5)) - 2*(base+1));
                if (bin >= rows) return invalidCard;
                uint first = table+2u+((bins+1u)>>1u);
                uint count = ((list>>24)+31u)>>5u;
                maskStart = first+bin*count;
                list = (list & 0x00ffffffu) | (count<<24);
            } else {
                uint bin = uint(int(floor(local[axis]*0.25)) - base);
                if (bin >= bins) return invalidCard;
                uint span = cards[table+2u+(bin>>1u)] >> (16u*(bin & 1u));
                list = ((list & 0x00ffffff) + (span & 255u)) | ((span << 16) & 0xff000000);
            }
        }
    }
    uint closest = invalidCard;
    float cost = 1e5;
    // Narrow lookups only apply to unpaired rigid geometry. Visit
    // set bits least-first so equal costs retain the original winner.
    if (maskStart != 0) {
        for (uint j = 0; j < (list >> 24); ++j) {
            uint bits = cards[maskStart+j];
            while (bits != 0) {
                uint offset = (list & 0x00ffffff) + j*32u + firstbitlow(bits);
                tryLayer(offset, map, false, direction, (float3x3)instance.world, inverse, p, density, cost, closest);
                bits &= bits-1u;
            }
        }
        return closest;
    }
    for (uint j = 0; j < (list >> 24); ++j) {
        uint offset = (list & 0x00ffffff) + j;
        tryLayer(offset, map, paired, direction, (float3x3)instance.world, inverse, p, density, cost, closest);
    }
    return closest;
}
