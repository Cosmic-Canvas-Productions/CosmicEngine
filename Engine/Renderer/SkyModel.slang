#pragma once
// Spherical clear sky in kilometers. All radiance here is per unit
// extraterrestrial normal illuminance. The solar disk stays analytic.
// Bruneton (2017) transmittance and Hillaire (2020) multiple scattering.
struct SkyConstants {
    float4 rayleigh;    // extinction = scattering, planet radius
    float4 absorption;  // ozone at peak density, Mie extinction at sea level
    float4 ground;      // diffuse albedo, atmosphere height
    float4 source;      // RGB chromaticity and sine of elevation
    float4 observer;    // altitude, aerosol g, source angle, multiple scattering
    float4 grade;       // sky tint, normalize to user-provided illuminance
    float4 layer;       // cloud fraction, base, thickness and extinction per km
    float4 weather;     // field offset in km, cosine and sine of world sun azimuth
};
[[vk::push_constant]] ConstantBuffer<SkyConstants> air;
[[vk::binding(0,0)]] Sampler2D<float4> toSpace;
[[vk::binding(1,0)]] Sampler2D<float4> multiple;
[[vk::binding(2,0)]] Sampler2D<float4> dome;
static const float pi = 3.141592653589793;
static const uint2 transSize = uint2(320,96);
static const uint2 scatterSize = uint2(64,48);
static const uint2 domeSize = uint2(256,192);
static const float3 observerY = float3(0.2126,0.7152,0.0722);

float radius() { return air.rayleigh.w; }
float thickness() { return air.ground.w; }
float horizon(float h) {
    return -sqrt(h*(2*radius()+h))/(radius()+h);
}

struct Span {
    float length;
    bool ground;
};

Span atmosphereSpan(float h, float mu) {
    float rmu = (radius()+h)*mu;
    float ground = h*(2*radius()+h);
    float disc = rmu*rmu-ground;
    Span result;
    result.ground = mu < horizon(h);
    if (result.ground)
        result.length = ground/max(1e-8,-rmu+sqrt(max(0,disc)));
    else {
        float delta = (thickness()-h)*(2*radius()+thickness()+h);
        float b = sqrt(max(rmu*rmu+delta,0));
        result.length = rmu > 0 ? delta/max(1e-8,b+rmu) : b-rmu;
    }
    return result;
}

// Use the difference of squared radii to preserve near-ground precision.
float heightAt(float h, float mu, float t) {
    float d = h*(2*radius()+h)+t*(2*(radius()+h)*mu+t);
    return max(0,d/(sqrt(max(0,radius()*radius()+d))+radius()));
}

struct Extinction {
    float3 molecules;
    float haze;
    float3 total;
};
Extinction mediumAt(float h) {
    Extinction m;
    m.molecules = air.rayleigh.rgb*exp(-h/8);
    float aerosol = air.absorption.a*exp(-h/1.2);
    m.haze = aerosol*0.9;
    m.total = m.molecules + aerosol + air.absorption.rgb*saturate(1-abs(h-25)/15);
    return m;
}

float2 lookupUV(float2 endpoint, uint2 extent) {
    return (saturate(endpoint)*(float2(extent)-1)+0.5)/float2(extent);
}

// Wrap the angular coordinate around the local tangent so a grazing ray
// sees the same high-resolution portion of the table at every altitude.
float2 transmittanceUV(float h, float mu) {
    float u = sqrt(saturate((mu-horizon(h))/(1-horizon(h))));
    return lookupUV(float2(u,sqrt(h/thickness())),transSize);
}

float3 solarTransmittance(float h, float mu) {
    float edge = horizon(h);
    float x = clamp((mu-edge)/max(1e-6,sin(air.observer.z)*sqrt(1-edge*edge)),-1,1);
    if (x <= -1) return 0;
    float visible = x >= 1 ? 1 : (acos(-x)+x*sqrt(1-x*x))/pi;
    return toSpace.SampleLevel(transmittanceUV(h,max(mu,edge)),0).rgb*visible;
}

float2 transferUV(float h, float mu) {
    // At 100 km the sun can be about ten degrees below the nominal
    // horizon. Retain the twilight interval and concentrate values near it.
    float u = sqrt(saturate((mu+0.25)/1.25));
    return lookupUV(float2(u,sqrt(h/thickness())),scatterSize);
}

float3 stepWeight(float3 sigma, float ds, float3 trans) {
    // Integral of attenuation across a locally constant segment. Series
    // near zero avoids subtracting two nearly equal floating point values.
    float3 tau = sigma*ds;
    return select(tau < 0.001, ds*(1-0.5*tau+tau*tau/6), (1-trans)/max(sigma,1e-15));
}

// Elevation is quadratic in the row coordinate on either side of the
// observer's horizon. Azimuth folds about the vertical plane of the sun.
float elevation(float y) {
    float x = 2*y-1;
    float dip = asin(horizon(air.observer.x));
    return dip + x*x*((x < 0 ? -0.5*pi : 0.5*pi)-dip);
}
float3 skyDirection(float2 uv) {
    float angle = elevation(uv.y);
    return float3(cos(angle)*cos(pi*uv.x),sin(angle),cos(angle)*sin(pi*uv.x));
}
float3 clearSky(float3 d) {
    float dip = asin(horizon(air.observer.x));
    float diff = asin(clamp(d.y,-1,1))-dip;
    float y = 0.5+0.5*sign(diff)*sqrt(abs(diff)/(0.5*pi-sign(diff)*dip));
    float x = atan2(abs(d.z),d.x)/pi;
    return dome.SampleLevel(float2(x,y),0).rgb;
}

