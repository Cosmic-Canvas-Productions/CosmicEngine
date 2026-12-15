#pragma once

// Camera and transport paths draw the same directional distribution.
// The density must account for every lobe that could have generated l.
// x is the conditional specular probability on the reflecting side.
// y selects diffuse transmission into the opposite hemisphere.
float2 scatterChances(SurfaceBRDF s) {
    float4 table = ggxResponse(s.nv,sqrt(sqrt(s.alphaSquared)));
    float3 weights = float3(0.2126,0.7152,0.0722);
    float sharp = dot(singleAlbedo(s.f0,table.xy),weights);
    float broad = dot(broadAlbedo(s.f0,s.diffuse,table),weights);
    float back = 0;
    if (thinSheet(s)) {
        SheetAlbedo a = sheetAlbedo(s,sqrt(sqrt(s.alphaSquared)),false);
        sharp = dot(a.single,weights);
        broad = dot(a.front,weights);
        float other = dot(a.back,weights);
        if (other > 0) back = clamp(other/max(sharp+broad+other,1e-6),0.05,0.9);
    }
    return float2(clamp(sharp/max(sharp+broad,1e-6),0.05,0.995),back);
}

float filmSpecularChance(SurfaceBRDF s) {
    float reflectance = filmResponse(dot(s.v,s.coat)).a;
    float diffuse = dot(filmDiffuse(s), float3(0.2126,0.7152,0.0722));
    return clamp(reflectance / max(reflectance + diffuse, 1e-6), 0.1, 0.99);
}

float lobeDensity(SurfaceBRDF s, float3 l, float chance) {
    if (dot(s.n,l) <= 0) return 0;
    return lerp(saturate(dot(s.n, l)) / pi, reflectionDensity(s, l), chance);
}

// The continuation and both explicit lighting strategies must use the
// complete mixture density, including the component not selected.
float scatterDensity(SurfaceBRDF s, float3 l, float2 chance) {
    if (chance.x < 0) return 0;
    if (chance.y > 0 && dot(s.n,l) < 0) return chance.y*saturate(-dot(s.n,l))/pi;
    float dry = lobeDensity(s,l,chance.x)*(1-chance.y);
    if (s.wet <= 0) return dry;
    float wet = lobeDensity(coatLobe(s), l, filmSpecularChance(s));
    return lerp(dry, wet, s.wet);
}

bool sampleScatter(SurfaceBRDF s, float3 face, float2 chance, float choice, float2 uv,
                   out float3 l, out float3 side, out float spread) {
    // Surface layers are exclusive. Transmission belongs to thin sheets
    // and a coating belongs to a solid surface, never the same receiver.
    bool coat = choice < s.wet;
    SurfaceBRDF selected = coat ? coatLobe(s) : s;
    bool reverse = choice < chance.y;
    bool glossy = coat ? choice < s.wet*filmSpecularChance(s)
                       : !reverse && choice - s.wet - chance.y < (1-s.wet)*(1-chance.y)*chance.x;
    float3 axis = reverse ? -selected.n : selected.n;
    side = reverse ? -face : face;
    l = glossy ? visibleReflection(selected,uv) : cosineDirection(axis,uv);
    spread = glossy ? 0.08 * sqrt(selected.alphaSquared) : 0.08;
    return dot(l,side) > 0 && dot(l,axis) > 0;
}
