#define COSMIC_VOXEL_BUILD
#include "IrradianceVolume.slang"
#include "GeometryStreams.slang"
#include "Coverage.slang"
#include "InstanceData.slang"
#include "PointSource.slang"

[[vk::binding(0,1)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(2,0)]] Sampler2D<float> sunDepth;

struct BuildRegion {
    float4 origin, scale;
    uint target, restore;
    uint instanceSlot, materialIndex, firstIndex, triangleCount;
    float layer, mip;
};
[[vk::push_constant]] ConstantBuffer<BuildRegion> build;
#include "VoxelSources.slang"

[shader("compute")]
[numthreads(128,1,1)]
void clearVoxelsCS(uint3 id : SV_DispatchThreadID) {
    if (id.x < 4) {
        field[id.x] = asuint(build.origin[id.x]);
        field[4+id.x] = asuint(build.scale[id.x]);
    }
    uint value = 0;
    if (build.restore != 0) value = field[voxelHeader+staticOffset+id.x];
    field[voxelHeader+build.target+id.x] = value;
}

float2 flatten(float3 x, uint axis) {
    return axis == 0 ? x.yz : axis == 1 ? x.zx : x.xy;
}
float turn(float2 a, float2 b) { return a.x*b.y-a.y*b.x; }
float3 positionInGrid(uint i) {
    float3 world = mul(instances[build.instanceSlot].world,float4(vertexPosition(i),1)).xyz;
    return (world-build.origin.xyz)*build.scale.xyz;
}
float4 vertexUV(uint i) { return asfloat(vertexStream.Load4(40*i+24)); }

// Store a small plane in each voxel. The high five bits prefer a
// sample near the cell center when several triangles cover it. Resolve
// sun visibility against the current depth map during integration.
uint packSurface(float3 n, float3 albedo, float3 cell) {
    float2 oct = n.xy / max(dot(abs(n),float3(1)),1e-6);
    if (n.z < 0) oct = (1-abs(oct.yx))*select(oct<0,-1.0,1.0);
    uint2 encoded = uint2(round(saturate(0.5*oct+0.5)*31));
    // This field stores the fraction returned to the next GI bounce,
    // not the direct surface's radiance. Never feed unbounded gain back.
    uint3 rgb = uint3(round(sqrt(transportFraction(albedo))*15));
    float3 offset = frac(cell)-0.5;
    float3 plane = n/build.scale.xyz;
    float t = dot(offset,plane)/dot(abs(plane),float3(1));
    uint height = uint(round(saturate(t+0.5)*31));
    uint priority = 1+uint(saturate(1-length(offset))*30);
    return (priority<<27) | (height<<22) | (rgb.r<<18) | (rgb.g<<14) | (rgb.b<<10) | (encoded.x<<5) | encoded.y;
}
float3 reflection(uint bits, float3 direction, float3 coord, bool secondary, bool local, uint seed, out float3 sky, out float3 lamps) {
    sky = 0;
    float2 xy = float2((bits>>5)&31,bits&31)*(2.0/31.0)-1;
    float3 n = float3(xy,1-abs(xy.x)-abs(xy.y));
    if (n.z < 0) n.xy = (1-abs(n.yx))*select(n.xy<0,-1.0,1.0);
    n = normalize(n);
    float3 rgb = float3((bits>>18)&15,(bits>>14)&15,(bits>>10)&15)/15.0;
    float3 albedo = rgb*rgb;
    float t = float((bits>>22)&31)/31-0.5;
    float3 center = build.origin.xyz+(floor(coord)+0.5)/build.scale.xyz;
    float3 world = center+n*(t*dot(abs(n),1/build.scale.xyz));
    if (dot(n,direction) > 0) n = -n;
    float3 reflected = 0;
    lamps = 0;
    if (local) lamps = albedo*voxelLamps(world,n,seed);
    if (secondary) {
        IrradianceSample incoming = probeLighting(world,n,firstBounce-build.target,build.origin.xyz,build.scale.xyz,
                                                  local);
        sky = albedo*incoming.visibility(n);
        reflected = albedo*incoming.bounce(n);
        lamps += albedo*incoming.lamps(n);
    }
    float nl = dot(n,grid[0].solar.xyz);
    if (nl <= 0) return reflected;
    float3 shadow = mul(grid[0].shadow,float4(world+n*0.014,1)).xyz;
    float depth = sunDepth.SampleLevel(shadow.xy*0.5+0.5,0);
    float gain = depth > shadow.z-0.00026 ? nl : 0;
    return reflected+albedo*gain;
}

[shader("compute")]
[numthreads(64,1,1)]
void voxelizeCS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= build.triangleCount) return;
    uint index = build.firstIndex + 3*id.x;
    uint i0 = indexStream[index], i1 = indexStream[index+1], i2 = indexStream[index+2];
    float3 a = positionInGrid(i0);
    float3 u = positionInGrid(i1)-a, v = positionInGrid(i2)-a;
    float3 plane = cross(u,v);
    float3 area = abs(plane);
    uint axis = area.x >= max(area.y,area.z) ? 0 : area.y >= area.z ? 1 : 2;
    float2 x = flatten(u,axis), y = flatten(v,axis), corner = flatten(a,axis);
    float det = turn(x,y);
    if (abs(det) < 1e-7) return;
    // Clip in floating point before conversion. A far caster can lie
    // billions of cells outside a tightly focused camera volume.
    float2 lower=corner+min(0,min(x,y)), upper=corner+max(0,max(x,y));
    if (any(upper<0) || any(lower>=voxelSide)) return;
    int2 lo=int2(max(0,floor(lower)));
    int2 hi=int2(min(float(voxelSide-1),floor(upper)));
    float3 face = normalize(plane*build.scale.xyz);
    float4 uv = vertexUV(i0), tu = vertexUV(i1)-uv, tv = vertexUV(i2)-uv;
    float4 material = materials[build.materialIndex];
    // Sample at the footprint of a voxel. A conservative edge margin
    // closes cracks between adjacent triangles without thickening
    // isolated subpixel foliage to entire walls.
    float3 edge = float3(length(x-y),length(y),length(x))*(0.2/abs(det));
    [loop] for (int j = lo.y; j <= hi.y; ++j) {
        [loop] for (int i = lo.x; i <= hi.x; ++i) {
            float2 d = float2(i,j)+0.5-corner;
            float2 b = float2(turn(d,y),turn(x,d))/det;
            float3 bary = float3(1-b.x-b.y,b);
            if (any(bary < -edge)) continue;
            bary = max(bary,0);
            b = bary.yz/(bary.x+bary.y+bary.z);
            float3 cell = a+u*b.x+v*b.y;
            if (any(cell < 0) || any(cell >= voxelSide)) continue;
            float4 st = uv+tu*b.x+tv*b.y;
            float4 tint = vertexTint(i0,i1,i2,float3(1-b.x-b.y,b));
            SurfaceInputs inputs=triangleInputs(uint3(i0,i1,i2),float3(1-b.x-b.y,b),
                float2(y.y,-x.y)/det,float2(-y.x,x.x)/det,build.materialIndex);
            if (!covered(material,st,build.materialIndex,tint.a,inputs)) continue;
            // Coverage uses the pinned full-resolution opacity. Sample
            // color from the permanent mip chain, independent of residency.
            MaterialExtras extra=materialExtras(build.materialIndex);
            extra.inputs=inputs;
            uint bits = extra.sampling.x;
            float3 coord = float3(textureUV(st,extra,bits),build.layer);
            float3 albedo;
            if ((materialFeatures&4u)!=0 && nativeColorActive(extra)) {
                float4 dx=(tu*y.y-tv*x.y)/det, dy=(tv*x.x-tu*y.x)/det;
                albedo=nativeBaseColor(st,dx,dy,extra).rgb;
            } else if (bits == 0) albedo = coarsePaint.SampleLevel(coord,build.mip).rgb;
            else {
                uint width, height, layers, levels;
                coarsePaint.GetDimensions(0,width,height,layers,levels);
                float2 footprint = exp2(build.mip) / float2(width,height);
                albedo = sampleConfigured(coarsePaint,coord,float2(footprint.x,0),float2(0,footprint.y),bits).rgb;
            }
            uint value = packSurface(face,albedo*tint.rgb,cell);
            InterlockedMax(field[build.target+voxelIndex(uint3(cell))],value);
        }
    }
}

groupshared float3 incident[64], incidentSky[64], incidentLocal[64];
groupshared float4 lobe[64];
groupshared uint lampBits[64];
void writeBand(uint first, float4 sky, float4 sun) {
    uint4 low = asuint(int4(round(clamp(sky*16384,-32768,32767))));
    uint4 high = asuint(int4(round(clamp(sun*16384,-32768,32767))));
    uint4 bits = (low&65535u) | (high<<16);
    [unroll] for (uint i = 0; i < 4; ++i) field[first+i] = bits[i];
}

// One workgroup integrates the same set of equal-area directions at
// every site. A lane visits at most one cell per major-axis crossing.
[shader("compute")]
[numthreads(64,1,1)]
void integrateVoxelsCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    float3 position = float3(group*4)+2.5;
    // Integration packs the secondary flag, lamp phase and visibility flag
    // in the same word used to restore fixed geometry during capture.
    bool secondary = (build.restore&1u) != 0;
    if (lane == 0 && all(group == 0)) field[3] = build.target;
    uint first = probeIndex(group)+build.target;
    // A site inside geometry would see the illuminated back of its own
    // receiver. Mark it invalid for trilinear reconstruction.
    if (field[voxelIndex(uint3(position))] != 0) {
        if (lane == 0) {
            writeBand(first,float4(0,0,0,-1),0);
            if ((build.restore&16u) != 0) {
                [loop] for (uint page = 0; page < sourcePages(); ++page) {
                    uint index = visibilityIndex(group,page);
                    field[index] = field[index+1] = 0;
                }
            }
        }
        return;
    }
    // Once a light field is established, refresh its local-lamp
    // coefficients on a staggered lattice. Never carry invalid probes.
    bool masks = (build.restore&16u) != 0 && sourceCount() > 0;
    uint phase = (build.restore>>1)&7u;
    uint prior = probeIndex(group)+firstBounce-build.target;
    bool refresh = phase == 0 || ((group.x+2*group.y+3*group.z+phase)&3u) == 0;
    if (!refresh && skyBand(probeBand(prior)).w < 0) refresh = true;
    bool local = sourceCount() > 0 && refresh;
    float y = 1-(2.0*lane+1)/64;
    float r = sqrt(saturate(1-y*y));
    float3 ray = float3(r*cos(lane*2.39996323),y,r*sin(lane*2.39996323));
    float3 delta = ray*build.scale.xyz;
    delta /= max(abs(delta.x),max(abs(delta.y),abs(delta.z)));
    float3 value = 0, sky = 1, lamps = 0;
    [loop] for (uint i = 0; i < voxelSide; ++i) {
        float3 coord = position+delta*(i+1.0);
        if (any(coord < 0) || any(coord >= voxelSide)) break;
        uint bits = field[voxelIndex(uint3(coord))];
        if (bits != 0) {
            uint seed = hash32(64*cellIndex(group,probeSide)+lane);
            value = reflection(bits,ray,coord,secondary,local,seed,sky,lamps);
            break;
        }
    }
    if (masks) {
        [loop] for (uint page = 0; page < sourcePages(); ++page) {
            uint bits = 0;
            uint i = page*64+lane;
            if (i < sourceCount()) {
                PointSource lamp = sourceAt(i);
                float3 p = position/build.scale.xyz + build.origin.xyz;
                float radius = lamp.positionRange.w+length(4/build.scale.xyz);
                float3 offset = p-lamp.positionRange.xyz;
                // A mesh source occupies cells of its own. Stop one major-axis
                // step outside its enclosing sphere to avoid self occlusion.
                float margin = lamp.triangles != 0 ? 1 : 0;
                if ((lamp.directional != 0 || lamp.positionRange.w == 0 || dot(offset,offset) < radius*radius) && visibleLamp(position,lamp,margin))
                    bits = 1u << (lane&31u);
            }
            lampBits[lane] = bits;
            GroupMemoryBarrierWithGroupSync();
            if (lane < 2) {
                uint mask = 0;
                [unroll] for (uint j = 0; j < 32; ++j) mask |= lampBits[32*lane+j];
                field[visibilityIndex(group,page)+lane] = mask;
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }
    incident[lane] = value;
    incidentSky[lane] = sky;
    incidentLocal[lane] = lamps;
    lobe[lane] = float4(2*ray,1)/64;
    GroupMemoryBarrierWithGroupSync();
    if (lane < 3) {
        float4 sunSum = 0, skySum = 0, lampSum = 0;
        [loop] for (uint i = 0; i < 64; ++i) {
            sunSum += incident[i][lane]*lobe[i];
            skySum += incidentSky[i][lane]*lobe[i];
            lampSum += incidentLocal[i][lane]*lobe[i];
        }
        writeBand(first+4*lane,skySum,sunSum);
        if (sourceCount() > 0) {
            uint index = lampIndex(first)+2*lane;
            if (refresh) {
                uint4 bits = (asuint(lampSum)+0x7fffu)>>16;
                field[index] = bits.x | (bits.z<<16);
                field[index+1] = bits.y | (bits.w<<16);
            } else {
                uint read = lampIndex(prior)+2*lane;
                field[index] = field[read];
                field[index+1] = field[read+1];
            }
        }
    }
}
