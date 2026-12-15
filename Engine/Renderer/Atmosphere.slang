#include "SkyModel.slang"
[[vk::binding(3,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeSpace;
[[vk::binding(4,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeMultiple;
[[vk::binding(5,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeDome;
[[vk::binding(6,0)]] RWStructuredBuffer<float4> harmonics;
[[vk::binding(7,0)]] [vk::image_format("rgba16f")] RWTexture2DArray<float4> skyCube;

[shader("compute")]
[numthreads(8,8,1)]
void atmosphereTransmittanceCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= transSize)) return;
    float2 uv = float2(id.xy)/float2(transSize-1);
    float h = uv.y*uv.y*thickness();
    float mu = lerp(horizon(h),1,uv.x*uv.x);
    float length = atmosphereSpan(h,mu).length;
    float3 depth = 0;
    const uint steps = 128;
    [loop] for (uint j = 0; j < steps; ++j) {
        float t = length*(j+0.5)/steps;
        depth += mediumAt(heightAt(h,mu,t)).total;
    }
    writeSpace[id.xy] = float4(exp(-depth*(length/steps)),1);
}

groupshared float3 incidentSamples[64];
groupshared float3 returnSamples[64];

[shader("compute")]
[numthreads(64,1,1)]
void atmosphereMultipleCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    float2 uv = float2(group.xy)/float2(scatterSize-1);
    float h = thickness()*uv.y*uv.y;
    float muSun = uv.x*uv.x*1.25-0.25;
    // Equal-area paired directions. Cancellation of odd terms reduces
    // bias near the terminator where only a thin band is illuminated.
    float mu = (float(lane%32)+0.5)/32*(lane < 32 ? 1 : -1);
    float phi = 2.39996323*(lane%32)+(lane < 32 ? 0 : pi);
    float cosine = mu*muSun+cos(phi)*sqrt(max(0,(1-muSun*muSun)*(1-mu*mu)));
    Span path = atmosphereSpan(h,mu);
    float3 incident = 0, feedback = 0, beam = 1;
    const uint steps = 40;
    [loop] for (uint j = 0; j < steps; ++j) {
        float t = path.length*(j+0.5)/steps;
        float altitude = heightAt(h,mu,t);
        float localSun = ((radius()+h)*muSun+t*cosine)/(radius()+altitude);
        Extinction m = mediumAt(altitude);
        float ds = path.length/steps;
        float3 next = exp(-ds*m.total);
        float3 fraction = beam*stepWeight(m.total,ds,next)*(m.molecules+m.haze);
        incident += fraction*solarTransmittance(altitude,localSun)/(4*pi);
        feedback += fraction;
        beam *= next;
    }
    if (path.ground) {
        float localSun = ((radius()+h)*muSun+path.length*cosine)/radius();
        incident += beam*air.ground.rgb*max(localSun,0)*solarTransmittance(0,localSun)/pi;
        feedback += beam*air.ground.rgb;
    }
    incidentSamples[lane] = incident;
    returnSamples[lane] = feedback;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 32; stride != 0; stride >>= 1) {
        if (lane < stride) {
            incidentSamples[lane] += incidentSamples[lane+stride];
            returnSamples[lane] += returnSamples[lane+stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) {
        float3 ratio = saturate(returnSamples[0]/64);
        float3 psi = incidentSamples[0]/(64*max(1-ratio,1e-4));
        writeMultiple[group.xy] = float4(psi,dot(ratio,observerY));
    }
}

[shader("compute")]
[numthreads(8,8,1)]
void atmosphereDomeCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= domeSize)) return;
    float3 d = skyDirection((float2(id.xy)+0.5)/float2(domeSize));
    float muSun = air.source.w;
    float c = clamp(muSun*d.y+sqrt(max(0,1-muSun*muSun))*d.x,-1,1);
    float h = air.observer.x;
    Span path = atmosphereSpan(h,d.y);
    float g = air.observer.y;
    float rayPhase = 3*(1+c*c)/(16*pi);
    float miePhase = 3*(1-g*g)*(1+c*c)/(8*pi*(2+g*g)*pow(max(1+g*g-2*g*c,1e-6),1.5));
    float3 beam = 1, incident = 0;
    const uint steps = 64;
    [loop] for (uint j = 0; j < steps; ++j) {
        float a = float(j)/steps, b = float(j+1)/steps;
        float ds = (b*b-a*a)*path.length;
        float t = a*a*path.length + ds*0.5;
        float altitude = heightAt(h,d.y,t);
        float localSun = ((radius()+h)*muSun+t*c)/(radius()+altitude);
        Extinction m = mediumAt(altitude);
        float3 next = exp(-ds*m.total);
        float3 direct = solarTransmittance(altitude,localSun);
        float3 extra = multiple.SampleLevel(transferUV(altitude,localSun),0).rgb*air.observer.w;
        incident += beam*stepWeight(m.total,ds,next)*
            (direct*(m.molecules*rayPhase+m.haze*miePhase) + (m.molecules+m.haze)*extra);
        beam *= next;
    }
    if (path.ground) {
        float localSun = ((radius()+h)*muSun+path.length*c)/radius();
        float3 extra = multiple.SampleLevel(transferUV(0,localSun),0).rgb*air.observer.w;
        incident += beam*air.ground.rgb*(solarTransmittance(0,localSun)*max(localSun,0)/pi+extra);
    }
    writeDome[id.xy] = float4(incident*air.source.rgb,dot(beam,observerY));
}

[[vk::binding(8,0)]] Sampler2D<float4> cloudDome;
[[vk::binding(10,0)]] Sampler2D<float4> sunlight;

float3 readSky(float3 d) {
    if (air.layer.x <= 0) return clearSky(d);
    float dip = asin(horizon(air.observer.x));
    float angle = asin(clamp(d.y,-1,1));
    float u = atan2(d.z,d.x)/(2*pi);
    if (angle > dip)
        return cloudDome.SampleLevel(float2(u,(angle-dip)/(0.5*pi-dip)),0).rgb;
    // The local ground exchanges radiance with the sky. Attenuate only
    // the directly illuminated part for the sunward column of weather.
    float3 ground = air.source.rgb*air.ground.rgb*max(0,air.source.w)*
                    solarTransmittance(0,air.source.w)/pi;
    float blocked = 1-sunlight.SampleLevel(float2(0.5),0).r;
    return max(0,clearSky(d)-blocked*ground);
}

groupshared float4 projected[128];

// Project the same sky seen by the path tracer into cosine-convolved SH.
// Each workgroup handles a coefficient. The final row integrates horizontal
// illuminance, including any artistic tint and excluding the solar disk.
[shader("compute")]
[numthreads(128,1,1)]
void atmosphereProjectCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    float4 value = 0;
    [loop] for (uint i = lane; i < domeSize.x*domeSize.y; i += 128) {
        uint2 xy = uint2(i%domeSize.x,i/domeSize.x);
        float2 uv = (float2(xy)+0.5)/float2(domeSize);
        float3 d = skyDirection(float2(air.layer.x > 0 ? 2*uv.x : uv.x,uv.y));
        float a = elevation(float(xy.y)/domeSize.y);
        float b = elevation(float(xy.y+1)/domeSize.y);
        float area = 2*pi*(sin(b)-sin(a))/domeSize.x;
        float3 source = air.layer.x > 0 ? readSky(d) : dome.SampleLevel(uv,0).rgb;
        float3 graded = source*air.grade.rgb;
        float basis = 0;
        switch (group.x) {
        case 0: basis = 1; break;
        case 1: basis = 2*d.x; break;
        case 2: basis = 2*d.y; break;
        case 3: basis = air.layer.x > 0 ? 2*d.z : 0; break;
        case 4: basis = 3.75*d.x*d.y; break;
        case 5: basis = air.layer.x > 0 ? 3.75*d.y*d.z : 0; break;
        case 6: basis = air.layer.x > 0 ? 3.75*d.x*d.z : 0; break;
        case 7: basis = 0.9375*(d.x*d.x-d.y*d.y); break;
        case 8: basis = 0.3125*(3*d.z*d.z-1); break;
        case 9: basis = max(d.y,0)*(4*pi); break;
        }
        // z-odd terms vanish for the clear sky by azimuthal symmetry.
        value += float4(graded,dot(source,observerY))*(area*basis/(4*pi));
    }
    projected[lane] = value;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 64; stride != 0; stride >>= 1) {
        if (lane < stride) projected[lane] += projected[lane+stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0) {
        float4 result = projected[0];
        if (group.x == 9) {
            float power = dot(result.rgb,observerY);
            float scale = (air.grade.w > 0 ? 1 : result.a)/max(1e-9,power);
            result = float4(result.rgb,scale);
            harmonics[10] = float4(air.grade.rgb*scale,asin(horizon(air.observer.x)));
        }
        harmonics[group.x] = result;
    }
}

float3 cubeDirection(uint face, float2 uv) {
    float x = uv.x, y = uv.y;
    float3 d = face == 0 ? float3(1,-y,-x) : face == 1 ? float3(-1,-y,x) :
               face == 2 ? float3(x,1,y) : face == 3 ? float3(x,-1,-y) :
               face == 4 ? float3(x,-y,1) : float3(-x,-y,-1);
    return normalize(d);
}

[shader("compute")]
[numthreads(8,8,1)]
void atmosphereCubeCS(uint3 id : SV_DispatchThreadID) {
    uint size, rows, layers;
    skyCube.GetDimensions(size,rows,layers);
    uint level = 9u - firstbithigh(size);
    if (any(id.xy >= size)) return;
    float3 n = cubeDirection(id.z,(float2(id.xy)+0.5)*(2.0/size)-1);
    float3 sum = 0;
    float weight = 0;
    if (level == 0) {
        sum = readSky(n);
        weight = 1;
    } else {
        // GGX split-sum prefilter at V=N, matching the imported panorama.
        float3 t = normalize(cross(abs(n.y) < 0.999 ? float3(0,1,0) : float3(1,0,0),n));
        float3 b = cross(n,t);
        float roughness = float(level)/9;
        float alpha = roughness*roughness;
        uint count = min(512u,8u << level);
        [loop] for (uint j = 0; j < count; ++j) {
            float u = (j+0.5)/count;
            float angle = 2*pi*float(reversebits(j))*2.3283064365386963e-10;
            float c = sqrt((1-u)/(1+(alpha*alpha-1)*u));
            float3 h = n*c+(t*cos(angle)+b*sin(angle))*sqrt(max(0,1-c*c));
            float3 d = 2*c*h-n;
            float cosine = 2*c*c-1;
            if (cosine > 0) {
                sum += readSky(d)*cosine;
                weight += cosine;
            }
        }
    }
    float3 color = sum*(harmonics[9].w/weight)*air.grade.rgb;
    skyCube[id] = float4(clamp(color,0,65504),1);
}
