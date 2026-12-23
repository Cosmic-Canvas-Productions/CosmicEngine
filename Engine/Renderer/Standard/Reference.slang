#define COSMIC_REFERENCE 1
#include "Standard.slang"
#include "Deferred.slang"
#include "RayMaterial.slang"
#include "Transport.slang"
#include "ReferenceMedium.slang"
#include "Iris.slang"

[[vk::binding(1, 3)]] Texture2D<float4> previousReference;

// Each light gets one explicit sample at the previous vertex. A BSDF
// or phase-function ray landing on that mesh supplies the complementary
// strategy. Use the same area-to-solid-angle Jacobian in both directions.
float3 lightHit(uint slot, float3 normal, float3 p, float3 previous, float previousPDF) {
    uint code = emitterCode(slot);
    if (code == 0) return 0;
    PointSource source = grid[0].points[code-1];
    float3 toPrevious = previous-p;
    float d2 = dot(toPrevious,toPrevious);
    float cosine = dot(normal,toPrevious)*rsqrt(max(d2,1e-20));
    if (cosine <= 0) return 0;
    float3 emission = emittedRadiance(source);
    if (previousPDF <= 0) return emission;
    float lightPDF = d2/(source.area*cosine);
    return emission*(rangeFade(source,previous)*powerWeight(previousPDF,lightPDF));
}

// Resolve the same alpha-over mesh layers as the camera. One independent
// uniform variate partitions the unit interval by front-to-back coverage.
// A rejected layer leaves the original medium segment and MIS PDFs intact.
RayContact coveredCameraHit(float3 start, float3 direction, float minimum, float maximum,
                            float width, float spread, float selectLayer) {
    if (minimum >= maximum) {
        RayContact miss = {maximum,0xffffffffu,0,float2(0),false};
        return miss;
    }
    const uint receiver = surfaceMask | paneMask;
    [loop] for (uint layer = 0; layer < 32; ++layer) {
        RayContact hit = traceSurface(start,direction,minimum,maximum,receiver | decalMask);
        if (!hit.valid() || hit.pane) return hit;
        float4 material = materials[drawPackets[hit.packet].z];
        if (material.y != 3) return hit;
        float3 position;
        float alpha;
        // Only the cone gradients and filtered alpha are live here. The
        // selected shading point is reconstructed once the medium is tested.
        resolveRayMaterial(hit,direction,max(width+spread*hit.t,0.00001),position,alpha);
        float coverage = decalCoverage(material,alpha);
        if (selectLayer < coverage || coverage >= 1) return hit;
        selectLayer = min((selectLayer-coverage)/(1-coverage),asfloat(0x3f7fffffu));
        // Step by one positive ULP. A fixed world-space bias would skip
        // shallow receiver surfaces immediately behind a rejected decal.
        minimum = min(maximum,asfloat(asuint(hit.t)+1u));
    }
    return traceSurface(start,direction,minimum,maximum,receiver);
}

float4 traceCameraSample(uint2 pixel, uint index) {
    SampleSequence rng = sequenceAt(pixel, index, object.seed);
    SampleSequence overlays = sequenceAt(pixel,index,object.seed^0x47b13a89u);
    float2 ndc = (float2(pixel) + nextPair(rng)) * camera.texel * 2 - 1;
    float3 right = object.viewProjection[0].xyz;
    float3 down = object.viewProjection[1].xyz;
    float3 forward = object.viewProjection[3].xyz;
    float2 lens = samplePupil(nextPair(rng),object.blades,object.pupilRotation,
                              object.pupilAspect)*object.apertureRadius;
    float3 eye = object.eyeTime.xyz;
    if (camera.shutterFraction > 0) {
        // Sample time independently of film and pupil. The camera
        // basis is re-orthogonalized before sampling any off-axis rays.
        float t = (nextPair(rng).x - 0.5)*camera.shutterFraction;
        float3 oldRight = camera.previousViewProjection[0].xyz;
        float3 oldDown = camera.previousViewProjection[1].xyz;
        float2 scale = lerp(float2(length(right),length(down)),
                            float2(length(oldRight),length(oldDown)),t);
        forward = normalize(lerp(forward,camera.previousViewProjection[3].xyz,t));
        float3 axis = normalize(lerp(normalize(right),normalize(oldRight),t));
        down = normalize(cross(forward,axis))*max(0.01,scale.y);
        right = normalize(cross(down,forward))*max(0.01,scale.x);
        eye = lerp(eye,camera.gainAndEye.yzw,t);
    }
    float3 image = forward + ndc.x * right / dot(right, right) + ndc.y * down / dot(down, down);
    float3 offset = normalize(right) * lens.x + normalize(down) * lens.y;
    float3 start = eye + offset;
    float3 direction = normalize(image * object.focusDistance - offset);
    float2 clip = cameraInterval(forward,direction);
    float minDistance = clip.x, cameraReach = clip.y;
    float spread = 2 * camera.texel.y / length(down);
    float width = 0;
    float depth = 150;
    float3 throughput = 1, total = 0;
    float previousPDF = 0;
    float3 previousVertex = start;
    // A straight-through pane is part of the current light connection.
    // Charge ordinary and medium vertices to the scattering budget, and
    // use an independent bound for the collapsed specular interfaces.
    uint bounce = 0, crossings = 0;
    [loop] for (uint step = 0; step <= object.bounces + maxPaneEvents; ++step) {
        // Mesh emitters are visible at every bounce. The spherical
        // comparison mode excludes its decorative shells on secondary rays.
        RayContact hit;
        if (bounce == 0) hit = coveredCameraHit(start,direction,minDistance,cameraReach,width,spread,nextPair(overlays).x);
        else hit = traceSurface(start,direction,minDistance,150,transportMask);
        if (step == 0 && hit.valid()) depth = dot(forward, direction) * hit.t;
        float interaction;
        if (sampleInteraction(start, direction, hit.t, rng, interaction)) {
            start += direction * interaction;
            previousVertex = start;
            minDistance = 0.0001;
            throughput *= grid[0].scatter.rgb;
            if (!any(throughput > 0)) break;
            total += throughput * directMedium(start, direction, bounce != object.bounces, rng);
            if (bounce == object.bounces) break;
            float3 next = samplePhase(direction, grid[0].scatter.w, nextPair(rng));
            previousPDF = hgPhase(dot(next, direction), grid[0].scatter.w);
            direction = next;
            width += spread * interaction;
            spread = max(spread, 0.08);
            if (bounce >= 2) {
                float survive = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.05, 0.95);
                if (nextPair(rng).x >= survive) break;
                throughput /= survive;
            }
            ++bounce;
            continue;
        }
        if (!hit.valid()) {
            total += throughput * environmentValue(start, direction, previousPDF);
            break;
        }
        width += spread * hit.t;
        if (hit.pane) {
            if (++crossings > maxPaneEvents) break;
            float3 face;
            float2 rt = hitPane(hit,direction,face);
            float sum = rt.x+rt.y;
            if (sum <= 0) break;
            float3 p = start + hit.t*direction;
            throughput *= sum;
            minDistance = 0.0001;
            if (nextPair(rng).x * sum < rt.x) {
                cameraReach = 150; // A reflected ray starts a new segment.
                direction = reflect(direction,face);
                start = rayStart(p,face);
                previousPDF = 0; // No explicit connection through a mirror.
                previousVertex = p;
            } else {
                // A straight-through ray retains the same far plane.
                cameraReach = max(0,cameraReach-hit.t);
                // Preserve both previousVertex and the directional density.
                // NEE uses deterministic T, continuation samples T / (R+T).
                // Both MIS evaluations use the same unmodified densities.
                start = p;
            }
            continue;
        }
        RayMaterial m = rayMaterial(hit, direction, max(width, 0.00001));
        if (m.kind == 2) {
            total += throughput * grid[0].photometry.w * 13000 * float3(1.63, 0.88, 0.32);
            break;
        }

        float3 p = start + hit.t * direction;
        if (m.kind == 5) {
            total += throughput*lightHit(drawPackets[hit.packet].y,m.face,p,previousVertex,previousPDF);
            break;
        }
        previousVertex = p;
        minDistance = 0.0001;
        SurfaceBRDF s = rayBRDF(m, -direction);
        // No complementary BSDF sample exists at the last allowed vertex.
        float2 chance = bounce == object.bounces ? float2(-1,0) : scatterChances(s);
        float3 direct = sampleDaylight(p,m.face,s,chance,rng);
        direct += sampleLamps(p,m.face,s,chance,camera.pointCount,rng);
        total += throughput * direct;
        if (bounce == object.bounces) break;

        float2 choice = nextPair(rng);
        float2 sampleUV = nextPair(rng);
        float3 side;
        float scatterSpread;
        if (!sampleScatter(s,m.face,chance,choice.x,sampleUV,direction,side,scatterSpread)) break;
        start = rayStart(p,side);
        previousPDF = scatterDensity(s, direction, chance);
        throughput *= evaluateDirect(s, direction) / max(previousPDF, 1e-20);
        float peak = max(throughput.x, max(throughput.y, throughput.z));
        if (peak <= 0) break;
        if (bounce >= 2) {
            float survive = clamp(peak, 0.05, 0.95);
            if (choice.y >= survive) break;
            throughput /= survive;
        }
        spread = max(spread, scatterSpread);
        ++bounce;
    }
    return float4(total * grid[0].photometry.z, depth);
}

float4 tracePixel(uint2 pixel) {
    float4 batch = 0;
    for (uint i = 0; i < object.sampleCount; ++i) {
        float4 value = traceCameraSample(pixel, object.firstSample + object.sampleBase + i);
        batch += all(isfinite(value)) ? max(value, 0) : float4(0);
    }
    batch /= float(object.sampleCount);
    if (object.sampleBase == 0) return batch;
    float4 history = previousReference.Load(int3(pixel, 0));
    history.rgb *= object.historyScale;
    float weight = float(object.sampleCount) / float(object.sampleBase + object.sampleCount);
    return history + (batch - history) * weight;
}

#ifdef COSMIC_SOFTWARE
[[vk::binding(24, 3)]] [vk::image_format("rgba32f")] RWTexture2D<float4> accumulated;

[shader("compute")]
[numthreads(8,8,1)]
void referenceCS(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    accumulated.GetDimensions(size.x, size.y);
    if (all(id.xy < size)) accumulated[id.xy] = tracePixel(id.xy);
}
#else
[shader("fragment")]
float4 referencePS(float4 position : SV_Position) : SV_Target {
    return tracePixel(uint2(position.xy));
}
#endif
