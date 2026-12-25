#pragma once

// The diagnostic lamps view still uses the same fixed sequence on either
// side of a visibility comparison. This override only affects unoccluded
// primary surfaces, including transparent forward draws.
[[vk::constant_id(2705)]]
const uint rasterLightSamples = 0;

// The GGX denominator evaluated on the *unnormalized* half vector gives
// a local variation scale in incident-direction space. It shrinks both at
// sharp glints and when the view is nearly opposed to the light.
float glossScale(float3 n, float3 halfAngle, float a2) {
    float c = dot(n,halfAngle);
    float3 tangent = cross(halfAngle,n);
    return dot(tangent,tangent) + a2*c*c;
}

float quadratureBlend(SurfaceBRDF s, float3 face, float r, float3 delta, float d2) {
    float r2 = r*r/d2;
    if (r2 >= .235) return 1;
    float3 halfAngle = s.v + delta * rsqrt(d2);
    float spread = glossScale(s.n,halfAngle,s.alphaSquared);
    float w = retroWeight(s);
    [branch] if (w > 0) {
        float retro = glossScale(s.n,retroView(s).v + delta*rsqrt(d2),s.alphaSquared);
        spread = w >= 1 ? retro : min(spread,retro);
    }
    float margin = min(abs(dot(face,delta)),abs(dot(s.n,delta)));
    if (s.wet > 0) {
        spread = min(spread,glossScale(s.coat,halfAngle,filmAlphaSquared()));
        margin = min(margin,abs(dot(s.coat,delta)));
    }
    // At a grazing angle a small projected source contributes little
    // diffuse light. Resolve horizon crossings for wide sources and use
    // the lobe width to catch glints at any distance. Keep the narrow
    // transition for a clear coat even on a rough substrate.
    float width = sqrt(r2 / max(spread,1e-12));
    // Roughness is stored to the fourth power (.224 to .4 here).
    float broad = s.wet > 0 ? 0 : smoothstep(.0025,.0256,s.alphaSquared);
    float gloss = smoothstep(.19+.26*broad,.42+.31*broad,width);
    float horizon = (1-smoothstep(.22*r,.53*r,margin))*smoothstep(.04,.09,r2);
    return max(gloss,max(smoothstep(.18,.235,r2),horizon));
}

[noinline]
float3 projectedDirect(SurfaceBRDF s, float3 face, PointSource light, EmitterProjection fit,
                       float3 p, float3 delta) {
    // For planar patches, plane + dot(N,p-center) is the integrated
    // one-sided projected area times distance. Each group uses its own
    // centroid for the inverse-cube geometric term.
    float4 dx = delta.x+fit.x, dy = delta.y+fit.y, dz = delta.z+fit.z;
    float4 inverse = rsqrt(dx*dx+dy*dy+dz*dz);
    float4 facing = max(0,light.plane - delta.x*light.normalX-delta.y*light.normalY-delta.z*light.normalZ);
    float4 weights = facing*inverse*inverse*inverse;

    // Integrate the remaining normals against a clamped cosine. The fit
    // was checked for directionality before accepting this approximation.
    float3 v = delta+fit.tail.xyz;
    float tailInverse = rsqrt(dot(v,v));
    float3 d = -v*tailInverse;
    float area = fit.linear.w + dot(d,fit.linear.xyz) + dot(d*d,fit.diagonal.xyz)
                 + dot(d*d.yzx,fit.mixed.xyz);
    float tail = max(0,area)*tailInverse*tailInverse;
    float total = dot(weights,float4(1)) + tail;
    if (total <= 0) return 0;
    float3 centroid = float3(dot(weights,fit.x),dot(weights,fit.y),dot(weights,fit.z))+tail*fit.tail.xyz;
    float3 toLight = delta + centroid/total;
    float reach = length(toLight);
    float3 direction = toLight/reach;
    if (!sideMatches(s,face,direction)) return 0;
    return evaluateDirect(s,direction)*emittedRadiance(light)*(rangeFade(light,p)*total*pathBeam(p,direction,reach));
}

// Only test this fixture. A back-facing first hit blocks the surfaces
// behind it, including other patches that face the receiver.
void panelHit(float3 p, float3 d, uint index, inout float distance, inout bool front) {
    LightTriangle t = emitterTriangle(index);
    float3 v = t.a-p;
    float3 n = cross(t.u,t.v);
    float denom = dot(n,d);
    if (abs(denom) < 1e-20) return;
    float hit = dot(v,n)/denom;
    if (hit <= 1e-6 || hit >= distance) return;
    float3 q = cross(v,d)/denom;
    float x = dot(q,t.v), y = -dot(q,t.u);
    if (x < 0 || y < 0 || x+y > 1) return;
    front = denom < 0;
    distance = hit;
}

float panelIntersection(PointSource light, EmitterProjection fit, float3 p, float3 d) {
    float distance = 1e30;
    bool front = false;
    if (fit.endNode == 0) {
        for (uint j = 0; j < light.triangles; ++j)
            panelHit(p,d,light.first+j,distance,front);
    } else {
        float3 inv = rcp(select(abs(d) > 1e-18,d,float3(1e-18)));
        uint i = fit.firstNode;
        [loop] while (i < fit.endNode) {
            EmitterRecord node = emittingRecords[i];
            float3 a = (asfloat(node.a.xyz)-p)*inv;
            float3 b = (asfloat(node.b.xyz)-p)*inv;
            float3 lo = min(a,b), hi = max(a,b);
            float start = max(max(0,lo.x),max(lo.y,lo.z));
            float end = min(min(distance,hi.x),min(hi.y,hi.z));
            if (start > end) {
                i = node.a.w;
                continue;
            }
            [loop] for (uint k = 0; k < node.b.w; ++k)
                panelHit(p,d,node.c[k],distance,front);
            ++i;
        }
    }
    return front ? distance : 0;
}

// A specular lobe can be narrower than a spherical quadrature cell.
// Sample that part of the integral in GGX visible-normal space instead.
float3 panelLobe(SurfaceBRDF s, float3 face, PointSource light, EmitterProjection fit, float3 p, bool coat) {
    const uint samples = 24;
    SurfaceBRDF b = coat ? coatLobe(s) : s;
    float3 sum = 0;
    [loop] for (uint j = 0; j < samples; ++j) {
        float2 uv = emitterSequence(j,samples,float2(0,0.5));
        float3 l = sampleGGX(b,uv);
        float nl = dot(b.n,l);
        if (nl <= 0 || dot(face,l) <= 0) continue;
        float reach = panelIntersection(light,fit,p,l);
        if (reach <= 0) continue;
        // Projected single scattering divided by the visible-normal
        // density. Cancel D analytically to keep the Fresnel*G2/G1 ratio.
        float nv = b.nv;
        float gv = projectedWidth(b,b.v,nv);
        float gl = projectedWidth(b,l,nl);
        float vh = sqrt(saturate(0.5+0.5*dot(b.v,l)));
        float3 f = coat ? float3(dielectricFresnel(vh,grid[0].filmRecycle.w))
                        : (1-b.weave.x)*surfaceFresnel(b,vh)*sheenUnderlying(b,nl);
        float ratio = nl*(nv+gv)/max(nl*gv+nv*gl,1e-8);
        sum += f*(ratio*pathBeam(p,l,reach));
    }
    return sum/samples;
}

// Deterministic quadrature integrates each nonzero lobe on its own.
// Partitioning a fixed 24-point sequence could miss a narrow glint.
float3 panelReflection(SurfaceBRDF s, float3 face, PointSource light, EmitterProjection fit, float3 p, bool coat) {
    float w = coat ? 0 : retroWeight(s);
    [branch] if (w <= 0) return panelLobe(s,face,light,fit,p,coat);
    float3 retro = panelLobe(retroView(s),face,light,fit,p,false);
    if (w >= 1) return retro;
    return (1-w)*panelLobe(s,face,light,fit,p,false) + w*retro;
}

float3 panelResponse(SurfaceBRDF s, float3 d, float dryWeight, float wetWeight) {
    float3 dry = sharpResponse(s,d)*(1-dryWeight)+broadProjected(s,d)/pi;
    if (s.wet <= 0) return dry;
    float nl = saturate(dot(s.coat,d));
    float3 diffuse = filmBase(s.diffuse)*filmResponse(dot(s.v,s.coat)).rgb*filmResponse(nl).rgb*(nl/pi);
    return lerp(dry,lerp(evaluateFilm(s,d),diffuse,wetWeight),s.wet);
}

// Bound the cost of large, finely tessellated luminaires. Each direction
// tests the full surface through its hierarchy. No area Jacobian appears
// in the estimate, regardless of how close the nearest triangle lies.
[noinline]
float3 densePanel(SurfaceBRDF s, float3 face, PointSource light, EmitterProjection fit, float3 p) {
    float2 chance = scatterChances(s);
    float3 result = 0;
    const uint paths = 64;
    [loop] for (uint j = 0; j < paths; ++j) {
        float2 uv = emitterSequence(j,paths,float2(0,0.5));
        float choice = frac((j+0.5)*0.754877666);
        float3 d, side;
        float spread;
        if (!sampleScatter(s,face,chance,choice,uv,d,side,spread)) continue;
        float reach = panelIntersection(light,fit,p,d);
        if (reach <= 0) continue;
        float pdf = scatterDensity(s,d,chance);
        if (pdf > 0) result += evaluateDirect(s,d)*(pathBeam(p,d,reach)/pdf);
    }
    return result*emittedRadiance(light)*(rangeFade(light,p)/paths);
}

// Subdivide the spherical image, not the physical triangle. The Jacobian
// of area sampling becomes ill-conditioned beside a large luminous panel.
// For a constant emitter the projected area, including its 1/r^2 term,
// is exactly the solid angle subtended by the subtriangle.
[noinline]
float3 panelDirect(SurfaceBRDF s, float3 face, PointSource light, float3 p, EmitterProjection fit, bool chart = false) {
    float dryWeight = chart || s.wet >= 1 ? 0 : 1-smoothstep(.001,.012,s.alphaSquared);
    float wetWeight = chart || s.wet <= 0 ? 0 : 1-smoothstep(.001,.012,filmAlphaSquared());
    float3 total = 0;
    if (dryWeight > 0) total += (1-s.wet)*dryWeight*panelReflection(s,face,light,fit,p,false);
    if (wetWeight > 0) total += s.wet*wetWeight*panelReflection(s,face,light,fit,p,true);
    for (uint j = 0; j < light.triangles; ++j) {
        LightTriangle t = emitterTriangle(light.first+j);
        float3 pa = t.a-p, pb = pa+t.u, pc = pa+t.v;
        if (!thinSheet(s) && max(dot(face,pa),max(dot(face,pb),dot(face,pc))) <= 0) continue;
        float3 normal = cross(t.u,t.v);
        float h = dot(normal,pa);
        if (h >= -1e-6 * length(normal)) continue;
        float3 a = normalize(pa), b = normalize(pb), c = normalize(pc);
        float longest = min(dot(a,b),min(dot(a,c),dot(b,c)));
        // Bisect the great-circle edges of large facets. Even very thin
        // facets can cross a specular peak, so test the longest arc.
        uint splits = longest < .24 ? 4 : longest < .80 ? 3 : longest < .954 ? 2 : longest < .989 ? 1 : 0;
        uint cells = 1u << (2*splits);
        for (uint i = 0; i < cells; ++i) {
            float3 x = a, y = b, z = c;
            for (uint k = 0; k < splits; ++k) {
                uint child = (i >> (2*k)) & 3;
                float3 xy = normalize(x+y), xz = normalize(x+z), yz = normalize(y+z);
                x = child == 0 ? x : (child == 1 ? xy : xz);
                y = child == 1 ? y : (child == 2 ? yz : xy);
                z = child == 2 ? z : (child == 0 ? xz : yz);
            }
            float3 d = normalize(x+y+z);
            if (!sideMatches(s,face,d)) continue;
            float denom = 1 + dot(x,y)+dot(y,z)+dot(z,x);
            float det = abs(dot(x,cross(y-x,z-x)));
            float omega = 2*atan2(det,denom);
            if (chart) {
                float cosine = saturate(dot(s.n,d));
                total += omega*float3(cosine,cosine,1);
            } else {
                float reach = h / min(-1e-14,dot(normal,d));
                total += panelResponse(s,d,dryWeight,wetWeight)*(omega*pathBeam(p,d,reach));
            }
        }
    }
    if (chart) return float3(total.x*emittedRadiance(light).r*.001,total.yz);
    return total*emittedRadiance(light)*rangeFade(light,p);
}
