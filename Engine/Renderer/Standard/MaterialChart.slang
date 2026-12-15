#pragma once

// A small tiled chart evaluated through the shipping BSDF. At 384x192
// each tile has 256 pixel lanes, each integrating 32 direction pairs.
// R is a perfect conductor, G a white dielectric and B a colored metal.
float3 materialChart(float2 uv, bool reciprocal, bool sheet, bool leaf = false) {
    uint2 xy = min(uint2(uv*float2(384,192)),uint2(383,191));
    uint2 cell = xy >> 4;
    uint2 local = xy & 15;
    float rough = 0.08 + 0.92*float(cell.y)/11;
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.n = float3(0,0,1);
    s.f0 = float3(1,0.04,0.72);
    s.diffuse = float3(0,1,0);
    if (sheet) {
        s.f0 = 0.04;
        s.diffuse = 1;
        s.weave = float2(leaf ? 0 : 0.84,0.5);
    }
    s.alphaSquared = rough*rough*rough*rough;
    float t = float(cell.x)/23;
    s.nv = reciprocal ? (local.x+0.5)/16 : 0.01+0.99*t*t;
    s.v = float3(sqrt(max(0,1-s.nv*s.nv)),0,s.nv);
    if (reciprocal) {
        float nl = (local.y+0.5)/16;
        float phi = pi*t;
        float3 l = float3(float2(cos(phi),sin(phi))*sqrt(1-nl*nl),nl);
        if (sheet) {
            float front = evaluateDirect(s,l).r/nl;
            float back = evaluateDirect(s,-l).r/nl;
            return float3(front+back,front,back);
        }
        return evaluateDry(s,l)/nl;
    }

    // Balance heuristic across a visible-normal and a projected-cosine
    // sample. Validate the product of the actual BSDF and sampling PDFs.
    float3 result = 0;
    const uint count = 32;
    uint lane = local.x + 16*local.y;
    [loop] for (uint j = 0; j < count; ++j) {
        uint k = ((lane*count+j)*3943u) & (count*256-1);
        float2 xi = float2((k+0.5)/float(count*256),float(reversebits(k) >> 8)/16777216.0);
        float3 a = visibleReflection(s,xi);
        float3 b = cosineDirection(s.n,xi);
        if (sheet) {
            float front = evaluateDirect(s,b).r/(reflectionDensity(s,b)+b.z/pi);
            if (a.z > 0) front += evaluateDirect(s,a).r/(reflectionDensity(s,a)+a.z/pi);
            float back = evaluateDirect(s,-b).r*pi/b.z;
            result += float3(front+back,front,back);
        } else {
            if (a.z > 0) result += evaluateDry(s,a)/(reflectionDensity(s,a)+a.z/pi);
            result += evaluateDry(s,b)/(reflectionDensity(s,b)+b.z/pi);
        }
    }
    return result/count;
}

// A ring of calibrated receivers around each source. Occlusion is disabled
// in the chart to permit an independent projected-solid-angle integral.
// R is irradiance (red, in thousands), G projected angle and B solid angle.
float3 emitterChart(float2 uv, bool nearField) {
    uint2 xy = min(uint2(uv*float2(384,192)),uint2(383,191));
    uint2 cell = xy >> 4;
    uint lane = (xy.x & 15) + 16*(xy.y & 15);
    uint sources = uint(grid[0].skyFrame.z);
    if (sources == 0) return 0;
    PointSource source = grid[0].points[(cell.y*24+cell.x)%sources];
    if (!meshSource(source)) return 0;
    float y = (cell.y+0.5)/6 - 1;
    float phi = 2*pi*(cell.x+0.25)/24;
    float r = sqrt(max(1-y*y,0));
    float3 axis = float3(r*cos(phi),y,r*sin(phi));
    if (nearField) {
        SurfaceBRDF card = (SurfaceBRDF)0;
        card.n = card.v = -axis;
        card.nv = 1;
        float3 p = source.positionRange.xyz + axis*(source.intensityRadius.w*1.1);
        return panelDirect(card,-axis,source,p,(EmitterProjection)0,true);
    }
    float3 p = source.positionRange.xyz + axis*(source.intensityRadius.w*3);
    float3 total = 0;
    for (uint j = 0; j < 32; ++j) {
        uint index = lane + j*256;
        float2 point = float2((index+0.5)/8192.0, float(reversebits(index) >> 8)/16777216.0);
        MeshSample m = sampleEmitter(source,p,point);
        if (m.pdf <= 0) continue;
        float cosine = saturate(dot(m.direction,-axis));
        total += float3(m.light.r*cosine*0.001,cosine/m.pdf,1/m.pdf);
    }
    return total/32;
}
