#pragma once

// A coating changes the BRDF, never the triangle's coverage or ray mask.
// World-space value noise with decorrelated octaves keeps the waterline
// continuous across UV seams, adjacent primitives and off-screen ray hits.
float poolHash(int2 p) {
    uint h = asuint(p.x) * 0x8da6b343u ^ asuint(p.y) * 0xd8163841u;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    return float(h ^ (h >> 16)) * (1.0 / 4294967296.0);
}

float poolNoise(float2 p) {
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    f = f*f*(3-2*f);
    return lerp(lerp(poolHash(cell), poolHash(cell+int2(1,0)), f.x),
                lerp(poolHash(cell+int2(0,1)), poolHash(cell+int2(1,1)), f.x), f.y);
}

float filmCoverage(float mask, float3 p, float3 face) {
    float2 setting = grid[0].film.xy;
    if (mask <= 0 || setting.x <= 0 || face.y < 0.95) return 0;
    float c = saturate(mask * setting.x);
    if (setting.y > 0 && c < 1) {
        float2 uv = p.xz * 0.92;
        float level = 0;
        float scale = 0.52;
        [unroll] for (int i = 0; i < 5; ++i) {
            level += scale * (poolNoise(uv) - 0.5);
            uv = float2(1.7*uv.x - 1.24*uv.y, 1.24*uv.x + 1.7*uv.y) + 71.8;
            scale *= 0.515;
        }
        c = lerp(c, smoothstep(-0.09, 0.09, c - 0.5 + level), setting.y);
    }
    return c;
}

// Use 254 intervals so half coverage and both endpoints are exact after
// the UNORM8 round trip. No extra G-buffer attachment is required.
float storeFilm(float coverage) { return round(coverage * 254) / 255; }
float loadFilm(float encoded) { return saturate(round(encoded * 255) / 254); }

void applyFilm(inout SurfaceBRDF s, float3 face, float coverage) {
    s.wet = coverage;
    s.coat = face;
    if (coverage > 0) {
        float3 n = normalize(lerp(face, s.n, grid[0].film.w));
        s.coat = dot(n,s.v) > 0.0001 ? n : face;
    }
}

float topCosine(SurfaceBRDF s, float3 l) {
    float c = dot(s.n, l);
    if (s.clear.amount > 0) c = max(c,dot(s.clear.normal,l));
    return s.wet > 0 ? max(c, dot(s.coat, l)) : c;
}

// KHR_materials_clearcoat uses a fixed 1.5 top interface and view-angle
// Schlick weighting for the whole layer, including the base emission.
float clearWeight(SurfaceLayer layer, float3 view) {
    float c = 1-saturate(abs(dot(layer.normal,view)));
    return layer.amount * (0.04+0.96*c*c*c*c*c);
}

SurfaceBRDF clearLobe(SurfaceBRDF s) {
    s.n = s.clear.normal;
    s.nv = max(0.0001,saturate(dot(s.n,s.v)));
    float alpha = s.clear.rough*s.clear.rough;
    s.alphaSquared = alpha*alpha;
    s.edgeLoss = 0;
    s.dielectric = 0;
    s.f0 = 1; // The layer's own Fresnel factor is already in clearWeight.
    s.diffuse = 0;
    s.weave = 0;
    s.wet = 0;
    s.clear = (SurfaceLayer)0;
    return s;
}

float clearAlbedo(SurfaceBRDF s) {
    return 1-ggxResponse(saturate(dot(s.clear.normal,s.v)),s.clear.rough).x;
}

float4 filmResponse(float cosine) {
    float x = sqrt(saturate(cosine)) * 127;
    uint i = min(uint(x), 126u);
    return lerp(grid[0].filmDirections[i], grid[0].filmDirections[i+1], x - float(i));
}

float dielectricFresnel(float c, float eta) {
    float t = sqrt(max(1 - (1-c*c)/(eta*eta), 0));
    float2 a = float2(c, c*eta), b = float2(eta*t, t);
    float2 r = (a-b) / (a+b);
    return 0.5 * dot(r,r);
}

// Sum all diffuse round trips in the porous base. The RGB throughput
// includes absorption on entry, exit and each total internal reflection.
float3 filmBase(float3 rho) {
    return rho * grid[0].filmMean.w / max(1 - rho*grid[0].filmRecycle.rgb, 1e-6);
}

float3 filmDiffuse(SurfaceBRDF s) {
    return filmBase(s.diffuse) * filmResponse(dot(s.coat, s.v)).rgb * grid[0].filmMean.rgb;
}

float filmAlphaSquared() {
    float a = grid[0].film.z * grid[0].film.z;
    return a*a;
}

SurfaceBRDF coatLobe(SurfaceBRDF s) {
    s.n = s.coat;
    s.nv = max(0.0001, saturate(dot(s.n, s.v)));
    s.alphaSquared = filmAlphaSquared();
    s.clear.anisotropy = 0;
    s.clear.retroreflection = 0;
    s.wet = 0;
    return s;
}

// Evaluate f * (N.L) including the water's own correlated Smith GGX
// reflection. Do not mix the two surface normals or roughness values.
float3 evaluateFilm(SurfaceBRDF s, float3 l, float cap = 0) {
    float nl = saturate(dot(s.coat, l));
    if (nl <= 0) return 0;
    float nv = max(saturate(dot(s.coat, s.v)), 0.0001);
    float3 h = (s.v + l) * rsqrt(max(dot(s.v+l,s.v+l), 1e-10));
    float nh = saturate(dot(s.coat,h));
    float vh = saturate(dot(s.v,h));
    float a2 = filmAlphaSquared();
    float d = ggxDensity(s.coat,s.v,l,h,nh,vh,a2,cap);
    float gv = nl * sqrt(nv*nv*(1-a2) + a2);
    float gl = nv * sqrt(nl*nl*(1-a2) + a2);
    float f = dielectricFresnel(vh, grid[0].filmRecycle.w);
    float3 diffuse = filmBase(s.diffuse) * filmResponse(nv).rgb * filmResponse(nl).rgb;
    return nl * (diffuse / pi + f * (0.5*d / max(gv+gl, 1e-8)));
}
