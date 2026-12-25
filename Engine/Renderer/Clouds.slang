#include "SkyModel.slang"

// Cloud density is a periodic 3D field in world kilometers. Weather,
// billows, erosion and a height profile share the field between view rays
// and direct solar shadows. The noise texture is generated once on device.
[[vk::binding(3,0)]] [vk::image_format("rgba16f")] RWTexture3D<float4> writeNoise;
[[vk::binding(4,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeShadowOrOrders;
[[vk::binding(5,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeClouds;
[[vk::binding(8,0)]] Sampler2D<float4> previousClouds;
[[vk::binding(9,0)]] Sampler3D<float4> field;

float3 hashCell(int3 cell, uint period) {
    uint3 v = (uint3(cell) & (period-1u))*1664525u+1013904223u;
    v.x += v.y*v.z;
    v.y += v.z*v.x;
    v.z += v.x*v.y;
    v ^= v >> 16;
    v.x += v.y*v.z;
    v.y += v.z*v.x;
    v.z += v.x*v.y;
    return float3(v >> 8)*(1.0/16777216.0);
}

float gradientNoise(float3 coord, uint period) {
    float3 p = coord*period;
    int3 base = int3(floor(p));
    float3 f = frac(p);
    float3 t = f*f*f*(f*(f*6-15)+10);
    float sum = 0;
    [unroll] for (int i = 0; i < 8; ++i) {
        int3 offset = (int3(i,i >> 1,i >> 2) & 1);
        float3 w = lerp(1-t,t,float3(offset));
        float3 g = 2*hashCell(base+offset,period)-1;
        g *= rsqrt(max(1e-8,dot(g,g)));
        sum += w.x*w.y*w.z*dot(g,f-offset);
    }
    return sum;
}

float cells(float3 coord, uint period) {
    float3 p = coord*period;
    int3 base = int3(floor(p));
    float3 f = frac(p);
    float best = 1;
    [loop] for (int i = 0; i < 27; ++i) {
        int3 offset = int3(i%3,(i/3)%3,i/9)-1;
        float3 v = float3(offset)+hashCell(base+offset,period)-f;
        best = min(best,dot(v,v));
    }
    return 1-sqrt(best);
}

[shader("compute")]
[numthreads(8,8,4)]
void cloudNoiseCS(uint3 id : SV_DispatchThreadID) {
    float3 p = (float3(id)+0.5)/128;
    float base = gradientNoise(p,4)+0.5*gradientNoise(p,8)+
                 0.25*gradientNoise(p,16)+0.125*gradientNoise(p,32);
    writeNoise[id] = float4(saturate(0.5+0.87*base),cells(p,4),cells(p,8),cells(p,16));
}

// Sky lookups are parameterized in the vertical plane of the sun. Rotate
// back to world coordinates before looking up the stationary weather.
float3 toWorld(float3 p) {
    float2 cs = air.weather.zw;
    return float3(p.x*cs.x-p.z*cs.y,p.y,p.z*cs.x+p.x*cs.y);
}

float layerHeight(float3 p) {
    // Radial surface relative to the local observer. Accurate near the
    // horizon where the straight ray eventually climbs above the clouds.
    float r = radius()+air.observer.x;
    float d = dot(p,p)+2*r*p.y;
    return d/(sqrt(max(r*r+d,1))+r);
}

float densityAt(float3 p, float h, bool detail) {
    float t = (h-air.layer.y)/air.layer.z;
    if (t <= 0 || t >= 1 || air.layer.x <= 0) return 0;
    float3 q = toWorld(p);
    q.xz += air.weather.xy;
    float4 weather = field.SampleLevel(float3(q.x/39,0.391,q.z/39),0);
    float coverage = saturate(air.layer.x+(weather.r-0.5)*0.68);
    if (coverage <= 0.001) return 0;
    float type = saturate(0.20+0.60*weather.b+0.32*weather.g);
    float taper = smoothstep(0,0.12,t)*(1-smoothstep(0.15+0.38*type,0.53+0.47*type,t));
    if (taper <= 0) return 0;
    // Wind shear, billow distortion and successively smaller eddies. Keep
    // the bottom ragged and the rising lobes rounded by reversing erosion.
    q.xz += t*t*float2(0.57,0.18);
    float4 curls = field.SampleLevel(q/2.38+0.268,0);
    q += (curls.gba-0.46)*0.16;
    float4 billow = field.SampleLevel(q/8.2,0);
    float bubble = dot(billow.gba,float3(0.56,0.29,0.15));
    float shape = 0.58*billow.r + 0.32*bubble + 0.10*curls.r + 0.102;
    float potential = shape*taper + coverage - 1;
    if (potential <= 0) return 0;
    float erosion = 0.117;
    if (detail) {
        float4 pores = field.SampleLevel(q/1.26,0);
        float4 fine = field.SampleLevel(q/0.355+pores.gba*0.063,0);
        float wisp = dot(curls.gba,float3(0.48,0.33,0.19));
        float hollows = dot(pores.gba,float3(0.46,0.33,0.21));
        float small = dot(fine.gba,float3(0.5,0.32,0.18));
        float edge = 0.10*wisp + 0.115*hollows + 0.069*small;
        erosion = lerp(0.275-edge,edge,smoothstep(0.02,0.63,t)) +
                  0.12*(pores.r-0.5)+0.067*(fine.r-0.5);
    }
    float d = saturate((potential-erosion)*4.8);
    return d*(0.6+0.4*coverage)*taper;
}

float toShell(float3 p, float3 direction, float shell) {
    float r = radius()+air.observer.x;
    float b = dot(p,direction)+r*direction.y;
    float c = (shell-layerHeight(p))*(2*r+shell+layerHeight(p));
    float edge = sqrt(max(0,b*b+c));
    return b > 0 ? c/max(edge+b,1e-7) : edge-b;
}

// Integrated transmittance in a plane perpendicular to the solar axis.
// The origin and projection width arrive in km in the unused color grade.
[shader("compute")]
[numthreads(8,8,1)]
void cloudShadowCS(uint3 id : SV_DispatchThreadID) {
    float mu = air.source.w;
    float3 sun = float3(sqrt(max(0,1-mu*mu)),mu,0);
    float2 uv = ((float2(id.xy)+0.5)/256-0.5)*air.grade.w;
    float3 start = air.grade.xyz + float3(-sun.y*uv.y,sun.x*uv.y,uv.x);
    float near = toShell(start,sun,air.layer.y);
    float far = toShell(start,sun,air.layer.y+air.layer.z);
    const uint count = 128;
    float ds = (far-near)/count;
    float tau = 0;
    if (mu > horizon(air.observer.x)) {
        [loop] for (uint j = 0; j < count; ++j) {
            float3 p = start+sun*(near+ds*(j+0.5));
            tau += densityAt(p,layerHeight(p),true)*ds*air.layer.w;
            if (tau > 18) break;
        }
    }
    writeShadowOrOrders[id.xy] = float4(exp(-tau),tau,0,1);
}

float3 solarAxisInDome() {
    float mu = air.source.w;
    return float3(sqrt(max(0,1-mu*mu)),mu,0);
}

float selfThickness(float3 p, float3 sun) {
    float length = clamp(toShell(p,sun,air.layer.y+air.layer.z),0,13);
    const uint count = 12;
    float tau = 0;
    [loop] for (uint i = 0; i < count; ++i) {
        float a = float(i)/count, b = float(i+1)/count;
        float3 point = p+sun*(length*(a*a+b*b)*0.5);
        tau += densityAt(point,layerHeight(point),i < 4)*(b*b-a*a);
    }
    return tau*length*air.layer.w;
}

float hg(float cosTheta, float g) {
    return (1-g*g)/(4*pi*pow(max(1e-5,1+g*g-2*g*cosTheta),1.5));
}

float4 cloudPhase(float cosine) {
    float4 lobes;
    // Successive scattering orders lose anisotropy and sample a broader
    // incident field. The first order is a two-lobe water droplet model.
    float spread = 1;
    [unroll] for (uint j = 0; j < 4; ++j) {
        lobes[j] = lerp(hg(cosine,0.78*spread),hg(cosine,-0.23*spread),0.17);
        spread *= 0.52;
    }
    return lobes;
}

// Short clear-atmosphere integral in front of the scattering layer. The
// distant sky already includes this segment, so only add its occluded part.
float3 frontAir(float3 d, float c, float reach, out float3 beam) {
    float h = air.observer.x;
    float g = air.observer.y;
    float ray = 3*(1+c*c)/(16*pi);
    float mie = 3*(1-g*g)*(1+c*c)/(8*pi*(2+g*g)*pow(max(1+g*g-2*g*c,1e-6),1.5));
    const uint steps = 12;
    float ds = reach/steps;
    float3 value = 0;
    beam = 1;
    [loop] for (uint j = 0; j < steps; ++j) {
        float t = ds*(j+0.5);
        float altitude = heightAt(h,d.y,t);
        float localSun = ((radius()+h)*air.source.w+t*c)/(radius()+altitude);
        Extinction m = mediumAt(altitude);
        float3 next = exp(-ds*m.total);
        float3 extra = multiple.SampleLevel(transferUV(altitude,localSun),0).rgb*air.observer.w;
        float3 direct = solarTransmittance(altitude,localSun);
        value += beam*stepWeight(m.total,ds,next)*
                 (direct*(m.molecules*ray+m.haze*mie)+(m.molecules+m.haze)*extra);
        beam *= next;
    }
    return value * air.source.rgb;
}

static const float2 cloudResolution = float2(2048,640);

float3 cloudDirection(float2 uv) {
    float angle = lerp(asin(horizon(air.observer.x)),0.5*pi,uv.y);
    return float3(cos(angle)*cos(2*pi*uv.x),sin(angle),cos(angle)*sin(2*pi*uv.x));
}

// Bicubic transport preserves fine wisps over multiple fractional texel
// displacements. The longitude wraps and the elevation clamps at the poles.
float4 advectedSky(Sampler2D<float4> history, float2 uv) {
    float2 pos = uv * cloudResolution;
    float2 center = floor(pos - 0.5) + 0.5;
    float2 t = pos - center;
    float2 a = t * (-0.5 + t * (1 - 0.5 * t));
    float2 b = 1 + t * t * (-2.5 + 1.5 * t);
    float2 c = t * (0.5 + t * (2 - 1.5 * t));
    float2 d = t * t * (-0.5 + 0.5 * t);
    float2 middle = b + c;
    float2 coordinates[3] = {center - 1, center + c / middle, center + 2};
    float2 weights[3] = {a, middle, d};
    float4 result = 0;
    [unroll] for (int j = 0; j < 3; ++j) {
        [unroll] for (int i = 0; i < 3; ++i) {
            float2 q = float2(coordinates[i].x, coordinates[j].y) / cloudResolution;
            result += weights[i].x * weights[j].y * history.SampleLevel(q, 0);
        }
    }
    return max(0,result);
}

[shader("compute")]
[numthreads(8,8,1)]
void cloudReprojectCS(uint3 id : SV_DispatchThreadID) {
    float2 uv = (float2(id.xy)+0.5)/cloudResolution;
    float3 d = cloudDirection(uv);
    float dip = asin(horizon(air.observer.x));
    float distance = previousClouds.SampleLevel(uv,0).w;
    float near = toShell(float3(0),d,air.layer.y);
    float far = toShell(float3(0),d,air.layer.y+air.layer.z);
    if (distance < near*0.99 || distance > far*1.01) distance = lerp(near,far,0.35);
    // For this pass only, weather.xy is current minus previous field
    // offset. Rotate this world displacement into the canonical solar sky.
    float2 cs = air.weather.zw;
    float2 delta = air.weather.xy;
    float3 shift = float3(dot(delta,cs),0,delta.y*cs.x-delta.x*cs.y);
    float3 old = normalize(d*distance+shift);
    float2 previousUV = float2(atan2(old.z,old.x)/(2*pi),
                               (asin(clamp(old.y,-1,1))-dip)/(0.5*pi-dip));
    float4 value = advectedSky(previousClouds,previousUV);
    // In a clear column the solar aureole is fixed to the sun, not the wind.
    if (value.w < near*0.01) value = float4(clearSky(d),0);
    writeClouds[id.xy] = value;
}

// Bind alternate cloud sets when the sun moves. Store the order integrals
// and geometry in a frame fixed to the sky at the last full evaluation.
// This keeps azimuthal rotation out of the temporal resampling loop.
[[vk::binding(7,0)]] [vk::image_format("rgba16f")] RWTexture2D<float4> writeMoments;
[[vk::binding(10,0)]] Sampler2D<float4> previousMoments;

struct Column {
    float4 orders;
    float4 moments; // opacity, first distance moment, ambient weight, first height moment
    float3 scattered;
};

static const float4 scatteringWeights = float4(1,0.58,0.34,0.19);

Column integrateColumn(float3 d, bool exact) {
    float3 sun = solarAxisInDome();
    float cosine = clamp(dot(d,sun),-1,1);
    float4 lobes = cloudPhase(cosine);
    float near = toShell(float3(0),d,air.layer.y);
    float far = toShell(float3(0),d,air.layer.y+air.layer.z);
    uint steps = uint(clamp(ceil((far-near)*57),96,224));
    float ds = (far-near)/steps;
    float transmission = 1;
    // For a sparse refresh the host supplies a direction centered in
    // the expected lifetime of this column, in the current solar frame.
    float horizontal = sqrt(max(0,1-air.grade.x*air.grade.x));
    float3 probe = exact ? sun : float3(cos(air.grade.y)*horizontal,air.grade.x,sin(air.grade.y)*horizontal);
    Column result = (Column)0;
    [loop] for (uint i = 0; i < steps; ++i) {
        float t = near+ds*(i+0.5);
        float3 p = d*t;
        float h = layerHeight(p);
        float density = densityAt(p,h,true);
        if (density <= 1e-5) continue;
        float optical = density*air.layer.w*ds;
        float opacity = 1-exp(-optical);
        float depth = selfThickness(p,probe);
        float4 visibility = exp(-depth*float4(1,0.5,0.25,0.125));
        float height = saturate((h-air.layer.y)/air.layer.z);
        float exposure = (0.26+0.86*height)*(1-0.65*density);
        float mass = transmission*opacity;
        result.orders += mass*visibility;
        result.moments.yzw += mass*float3(t,exposure,h);
        if (exact) {
            float localSun = ((radius()+air.observer.x)*sun.y+t*cosine)/(radius()+air.observer.x+h);
            float3 direct = solarTransmittance(h+air.observer.x,localSun);
            float source = dot(lobes*visibility,scatteringWeights);
            float3 ambient = multiple.SampleLevel(transferUV(h+air.observer.x,localSun),0).rgb;
            float3 radiance = (direct*source+ambient*exposure)*air.source.rgb;
            result.scattered += mass*radiance;
        }
        transmission *= 1-opacity;
        if (transmission < 0.00005) break;
    }
    result.moments.x = 1-transmission;
    return result;
}

float4 atmosphereAndClouds(float3 d, Column column) {
    float3 clear = clearSky(d);
    float opacity = column.moments.x;
    if (opacity <= 1e-5) return float4(clear,0);
    float distance = column.moments.y / opacity;
    float cosine = clamp(dot(d,solarAxisInDome()),-1,1);
    float3 path;
    float3 front = frontAir(d,cosine,distance,path);
    float3 result = (1-opacity)*clear+opacity*front+path*column.scattered;
    return float4(result,distance);
}

uint2 columnPixel(uint2 pixel) {
    if (air.grade.w >= 2) {
        // The grade is used only in the projection passes. The host
        // supplies a Bayer-ordered 4x4 phase here for partial refreshes.
        uint phase = uint(air.grade.w) - 2;
        pixel = 4*pixel + uint2(phase & 3,phase >> 2);
    }
    return pixel;
}

[shader("compute")]
[numthreads(8,8,1)]
void cloudDomeCS(uint3 id : SV_DispatchThreadID) {
    uint2 pixel = columnPixel(id.xy);
    float3 d = cloudDirection((float2(pixel)+0.5)/cloudResolution);
    if (air.layer.x <= 0) writeClouds[pixel] = float4(clearSky(d),0);
    else writeClouds[pixel] = atmosphereAndClouds(d,integrateColumn(d,true));
}

// air.grade.z is the change in solar azimuth since the last full update
// in turns. Rotate the direction into today's solar frame for the march.
// The fresh full dome also supplies the ordinary exact cut frame.
[shader("compute")]
[numthreads(8,8,1)]
void cloudColumnCS(uint3 id : SV_DispatchThreadID) {
    uint2 pixel = columnPixel(id.xy);
    float2 uv = (float2(pixel)+0.5)/cloudResolution;
    uv.x -= air.grade.z;
    float3 d = cloudDirection(uv);
    bool exact = air.grade.w < 2;
    Column column = integrateColumn(d,exact);
    writeShadowOrOrders[pixel] = column.orders;
    writeMoments[pixel] = column.moments;
    if (exact) writeClouds[pixel] = atmosphereAndClouds(d,column);
}

float2 boundedDepth(float3 d) {
    return float2(toShell(float3(0),d,air.layer.y),toShell(float3(0),d,air.layer.y+air.layer.z));
}

[shader("compute")]
[numthreads(8,8,1)]
void cloudAdvectCS(uint3 id : SV_DispatchThreadID) {
    float2 uv = (float2(id.xy)+0.5)/cloudResolution;
    float3 d = cloudDirection(uv);
    float2 segment = boundedDepth(d);
    float4 moments = previousMoments.SampleLevel(uv,0);
    float distance = moments.y/max(moments.x,1e-5);
    if (distance < segment.x*0.99 || distance > segment.y*1.01)
        distance = lerp(segment.x,segment.y,0.35);
    // grade.xy is wind displacement in the frozen frame in kilometers.
    float3 old = normalize(d*distance+float3(air.grade.x,0,air.grade.y));
    float dip = asin(horizon(air.observer.x));
    float2 prev = float2(atan2(old.z,old.x)/(2*pi),(asin(clamp(old.y,-1,1))-dip)/(0.5*pi-dip));
    writeShadowOrOrders[id.xy] = advectedSky(previousClouds,prev);
    writeMoments[id.xy] = advectedSky(previousMoments,prev);
}

[shader("compute")]
[numthreads(8,8,1)]
void cloudRelightCS(uint3 id : SV_DispatchThreadID) {
    float2 uv = (float2(id.xy)+0.5)/cloudResolution;
    float3 d = cloudDirection(uv);
    // Near a low sun a short change in viewing angle can expose a
    // strongly forward-scattering rim along a long self-shadowed path.
    // March that sector now, feathering the transition in both angles.
    float sector = (1-smoothstep(0.35,0.46,air.source.w)) *
                   smoothstep(0.88,0.94,dot(d,solarAxisInDome()));
    float4 exact = 0;
    [branch] if (sector > 0) {
        exact = atmosphereAndClouds(d,integrateColumn(d,true));
        if (sector >= 1) {
            writeClouds[id.xy] = exact;
            return;
        }
    }
    uv.x += air.grade.z;
    Column column = (Column)0;
    float4 m = previousMoments.SampleLevel(uv,0);
    if (m.x > 1e-5) {
        float opacity = saturate(m.x);
        float2 segment = boundedDepth(d);
        float t = clamp(m.y/m.x,segment.x,segment.y);
        float h = clamp(m.w/m.x,air.layer.y,air.layer.y+air.layer.z);
        column.moments.xy = float2(opacity,t*opacity);
        float cosine = clamp(dot(d,solarAxisInDome()),-1,1);
        // Keep the four occlusion orders separate. Re-evaluate the solar
        // phase, spectrum, sky and foreground extinction at this instant.
        float4 orders = clamp(previousClouds.SampleLevel(uv,0),0,opacity);
        float source = dot(cloudPhase(cosine)*orders,scatteringWeights);
        float localSun = ((radius()+air.observer.x)*air.source.w+t*cosine)/(radius()+air.observer.x+h);
        float3 direct = solarTransmittance(h+air.observer.x,localSun);
        float3 ambient = multiple.SampleLevel(transferUV(h+air.observer.x,localSun),0).rgb;
        column.scattered = (direct*source+ambient*clamp(m.z,0,1.12*opacity))*air.source.rgb;
    }
    writeClouds[id.xy] = lerp(atmosphereAndClouds(d,column),exact,sector);
}
