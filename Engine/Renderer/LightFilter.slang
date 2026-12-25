#include "Deferred.slang"
#include "LightTargets.slang"
#include "Lighting.slang"

struct LightingView {
    float4x4 viewProjection;
    float4 eyeTime;
};
[[vk::push_constant]] ConstantBuffer<LightingView> view;

bool insideFrame(int2 p) { return all(p >= 0) && all((float2(p)+0.5) * camera.texel < 1.0); }

struct LightHistory {
    float4 diffuse : SV_Target0;
    float4 glossy : SV_Target1;
    float4 direct : SV_Target2;
    float4 guide : SV_Target3;
};

// A valid four-stop exposure change scales the second moment by 256.
// Keep the full precision of ordinary half moments. Values beyond that
// range use negative RMS instead of clipping the variance of bright light.
float4 packDiffuseHistory(float4 value) {
    return float4(min(value.rgb,65504.0),
                  value.a > 65504.0 ? -min(sqrt(value.a),65504.0) : value.a);
}

float4 diffuseMoments(float4 encoded) {
    return float4(encoded.rgb,diffuseMoment(encoded.a));
}

// A single bright reflection can exceed sqrt(65504) before temporal
// averaging. Store RMS in glossy alpha so the half-float history cannot
// mistake a saturated second moment for zero variance. Do all blending
// in the linear second moment, including the mirror reprojection.
float4 glossyMoments(float4 encoded) {
    return float4(encoded.rgb,square(encoded.a));
}

float4 packGlossy(float4 moments) {
    return float4(min(moments.rgb,65504.0),min(sqrt(max(0,moments.a)),65504.0));
}

// For reflection motion, project the virtual point behind the reflector.
// The corresponding visible history sample is the old eye ray's
// intersection with the tangent plane, not the primary surface motion.
float mirrorHistory(float3 p, float3 face, float3 viewDirection, float distance,
                    float tolerance, out float4 radiance) {
    radiance = 0;
    float3 virtualPoint = p - distance * viewDirection;
    float3 eye = camera.gainAndEye.yzw;
    float3 axis = normalize(-camera.previousViewProjection[2].xyz);
    float oldDepth = dot(virtualPoint-eye,axis);
    if (parallelCamera()) eye = virtualPoint-axis*oldDepth;
    float3 toVirtual = virtualPoint - eye;
    float d = dot(face, toVirtual);
    if (d >= -0.0001) return 0;
    float t = dot(face, p-eye) / d;
    float4 projected = mul(camera.previousViewProjection, float4(virtualPoint,1));
    if (projected.w <= 0 || t <= 0 || t >= 1) return 0;
    float2 uv = projected.xy / projected.w * 0.5 + 0.5;
    float2 coordinate = uv / camera.texel - 0.5;
    float oldHit = length(toVirtual) * (1-t);
    float code = 0.875 * oldHit / (3 + oldHit);
    float2 fraction = frac(coordinate);
    float weight = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 delta = int2(i & 1, i >> 1);
        int3 q = int3(int2(floor(coordinate)) + delta, 0);
        if (!insideFrame(q.xy)) continue;
        float4 old = previousGuide.Load(q);
        if (old.x <= 0 || abs(old.x - (parallelCamera() ? oldDepth : projected.w)*t) > tolerance || frac(old.w) <= 0) continue;
        float2 factors = select(delta != 0, fraction, 1 - fraction);
        float agreement = smoothstep(0.94, 0.995, dot(face,decodeNormal(old.yz)));
        float w = factors.x * factors.y * agreement * exp2(-9*abs(frac(old.w)-code));
        radiance += w * glossyMoments(previousGlossy.Load(q));
        weight += w;
    }
    radiance /= max(0.001, weight);
    return smoothstep(0.02, 0.75, weight);
}

float roughness(float4 material) {
    float base = round(material.w * 255) == 1 ? 0.12 : clamp(material.x, 0.08, 1);
    return material.z > 0 && !sheetKind(round(material.w*255)) ? lerp(base, grid[0].film.z, saturate(material.z * 4)) : base;
}

// Local radiance is nonnegative. Carry three material bits in the
// signs of its RGB channels between reprojection and the first pass.
// The sun visibility in alpha is independent of the surface tint.
uint3 lampTint(float3 base) {
    // Ignore small differences in textured midtones. Distinguish near
    // black and channels more than two stops below the brightest one.
    float peak = max(base.r,max(base.g,base.b));
    return uint3(base >= max(.015,.25*peak))*0x80000000u;
}

float3 tagLamp(float3 color, uint3 tint) {
    return asfloat(asuint(abs(color)) | tint);
}

bool sameLampTint(float3 value, uint3 tint) {
    return all((asuint(value)&0x80000000u) == tint);
}

[shader("fragment")]
LightHistory reprojectLightPS(float4 position : SV_Position) {
    int3 p = int3(int2(position.xy),0);
    float depth = sceneDepth.Load(p);
    if (depth <= 0) return (LightHistory)0;
    float2 uv = position.xy * camera.texel;
    float4 h = mul(camera.inverseViewProjection, float4(uv * 2 - 1, depth, 1));
    float3 world = h.xyz / h.w;
    float4 normal = normalImage.Load(p);
    float4 broad = diffuseImage.Load(p);
    // A borrowed sample has a negative count. An emitter has no
    // lighting estimate and must never seed a black lighting history.
    float4 packed = surfaceImage.Load(p);
    uint kind = uint(round(packed.w*255));
    if (broad.a == 0 && (kind == 2 || kind == 5)) return (LightHistory)0;
    int3 source = broad.a < 0 ? int3(lightingPartner(uint2(p.xy),camera.phase),0) : p;
    float4 specular = glossyImage.Load(source);
    // Keep the frame count in the integer part and a bounded reflection
    // distance in the fractional part of the fp16 guide.
    float distanceCode = 0.875 * specular.w / (3 + specular.w);
    LightHistory result;
    float3 sampleD = broad.a < 0 ? diffuseImage.Load(source).rgb : broad.rgb;
    float4 currentDiffuse = float4(sampleD,square(brightness(sampleD)));
    result.diffuse = packDiffuseHistory(currentDiffuse);
    result.glossy = float4(specular.rgb, brightness(specular.rgb));
    result.direct = localImage.Load(p);
    uint3 tint = lampTint(baseImage.Load(p).rgb);
    result.direct.rgb = tagLamp(result.direct.rgb,tint);
    // Decode before any early return or diagnostic override. Only raw
    // direct alpha carries this bit. History always stores visibility.
    bool fixedSun = result.direct.a < 0;
    if (fixedSun) result.direct.a = result.direct.a == -2 ? 0 : -result.direct.a;
    // Carry the current budget through the unused solar channel in its
    // diagnostic view. Preserve geometry and diffuse moments for the next
    // frame's sample allocation, even on an early history rejection.
    if (camera.debug == 44) result.direct.a = broad.a;
    result.guide = float4(parallelCamera() ? cameraDepth(world) : rcp(h.w), normal.zw, 1 + distanceCode);
    float gain = camera.gainAndEye.x;
    if (camera.history == 0 || camera.cacheIteration == 0 || gain > 16 || gain < 0.0625) return result;

    float4 trajectory = velocityImage.Load(p);
    trajectory.w = max(0,trajectory.w); // A stationary texture age carries no travel.
    float2 previousUV = uv + trajectory.xy;
    float expected = trajectory.z;
    if (expected <= 0 || any(previousUV < 0) || any(previousUV >= 1)) return result;

    // Reject invalid bilinear taps individually at silhouettes. Projected
    // footprints widen on grazing surfaces but never bridge a deep edge.
    float3 face = decodeNormal(normal.zw);
    float3 v = towardCamera(view.eyeTime.xyz,world);
    float tangent = rcp(max(0.1, abs(dot(v, face))));
    float tolerance = 0.0015 * expected + expected * camera.texel.y * 1.8 * tangent;
    // Jitter samples the footprint of a fixed pixel. Resampling the
    // history across neighbors on every frame would repeatedly blur the
    // penumbra. Keep depth, orientation and coverage rejection active.
    bool stationary = (camera.flags & 4u) != 0 && trajectory.w == 0;
    float2 samplePoint = stationary ? position.xy - 0.5 : previousUV / camera.texel - 0.5;
    int2 base = int2(floor(samplePoint));
    float2 fraction = frac(samplePoint);
    float weight = 0, age = 0, distanceHistory = 0;
    float lampWeight = 0;
    float4 diffuse = 0, glossy = 0, direct = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        if (stationary && i != 0) continue;
        int2 delta = int2(i & 1, i >> 1);
        int3 q = int3(base + delta, 0);
        if (!insideFrame(q.xy)) continue;
        float4 old = previousGuide.Load(q);
        if (old.x <= 0 || abs(old.x - expected) > tolerance) continue;
        float2 factors = select(delta != 0, fraction, 1 - fraction);
        float agreement = smoothstep(0.86, 0.98, dot(face, decodeNormal(old.yz)));
        float w = factors.x * factors.y * agreement;
        weight += w;
        age += w * floor(old.w);
        distanceHistory += w * frac(old.w);
        diffuse += w * diffuseMoments(previousDiffuse.Load(q));
        glossy += w * glossyMoments(previousGlossy.Load(q));
        float4 lamp = previousLocal.Load(q);
        float wl = sameLampTint(lamp.rgb,tint) ? w : 0;
        direct += float4(wl*abs(lamp.rgb),w*lamp.a);
        lampWeight += wl;
    }
    if (weight < 0.08) return result;
    float4 correction = float4(gain, gain, gain, gain*gain) / weight;
    diffuse *= correction;
    glossy *= correction;
    float lampSupport = max(lampWeight,.001);
    direct *= float4(gain, gain, gain, 1) / float4(lampSupport.xxx,weight);
    age = clamp(age / weight + 1, 1, 48);
    float trust = smoothstep(0.04, 0.8, weight);
    float blend = (1 - 1 / age) * trust;
    float rough = roughness(packed);
    float3 oldView = parallelCamera() ? normalize(camera.previousViewProjection[2].xyz) :
                                      normalize(camera.gainAndEye.yzw - world);
    float motion = length(v - oldView);
    // The sample distance correlates with the brightness of a reflection.
    // Predict static wet-surface motion from earlier samples. Letting a
    // fresh, exceptional hit choose its own temporal weight favors it.
    bool film = packed.z > 0 && !sheetKind(round(packed.w*255));
    bool predict = film && trajectory.w == 0 && rough < .45 && movingCamera() && (camera.flags & 1u) != 0;
    float previousCode = distanceHistory / weight;
    float oldDistance = 3*previousCode / max(.001,.875-previousCode);
    float hit = predict ? min(rayReach(),oldDistance) : specular.w;
    float parallax = predict ? 0 : abs(previousCode - distanceCode);
    float glossyTrust = exp2(-motion * (1 + parallax * 8) / (rough * rough + 0.005));

    if (film && rough < 0.45 && hit > 0 && motion > 0.00001) {
        float4 virtualSignal;
        float valid = mirrorHistory(world,face,v,hit,tolerance,virtualSignal);
        virtualSignal *= float4(gain,gain,gain,gain*gain);
        // A broad dry lobe still follows the surface on partially wet stone.
        float share = saturate(packed.z * 1.8) * (1 - smoothstep(0.18,0.45,rough));
        float a = glossyTrust * (1-share);
        float b = valid * share * exp2(-motion * (1+8*grid[0].film.w));
        glossyTrust = a + b;
        glossy = (a * glossy + b * virtualSignal) / max(glossyTrust, 1e-6);
    }
    // A changed pose can cast a moving shadow onto an otherwise still
    // surface. Reject contradictory sun visibility immediately, shorten
    // local and glossy memory, and allow diffuse to track slower bounces.
    bool dynamicScene = (camera.flags & 8u) != 0;
    float lampTrustScale = 1;
    if (dynamicScene) {
        // Motion compensated samples retain the same texture location
        // while their illumination changes as they travel through space.
        blend = min(blend,0.963)*exp2(-trajectory.w*12);
        lampTrustScale = exp2(-trajectory.w*11);
        glossyTrust *= 1.0 - 0.9 * smoothstep(0.06,0.26,parallax);
    }
    // Indirect light can travel beyond a flashlight's reach. Restrict
    // direct-light rejection to the old and new footprints of the beam.
    float diffuseBlend = blend;
    bool movingSource = any(grid[0].moving.xy != 0);
    if (movingSource) {
        // Keep roughly two previous frames of indirect illumination.
        // Direct visibility can change in one frame at a beam edge.
        diffuseBlend = min(blend,0.66);
        glossyTrust *= 0.65;
        if (movingLightAt(world)) lampTrustScale *= 0.04;
    }
    result.diffuse = packDiffuseHistory(lerp(currentDiffuse,diffuse,diffuseBlend));
    // In a stationary TAA shot the final image integrates subpixel
    // coverage a second time. A long inner average would heavily weight
    // the first few jittered reflections and keep their outliers alive.
    float sharp = film && stationary && (camera.flags & 1u) != 0 ? 1-smoothstep(0.12,0.38,rough) : 0;
    float glossyBlend = lerp(blend,min(blend,0.75),sharp);
    if (predict) glossyBlend = min(glossyBlend,.875);
    result.glossy = packGlossy(lerp(glossyMoments(result.glossy), glossy, glossyBlend * glossyTrust));
    // Cap the local-light history. Repeated bilinear reprojection
    // otherwise softens texture detail on the stone and glass.
    float lampTrust = packed.z > 0 ? exp2(-motion / (0.008 + rough*rough)) : 1;
    // Only a fraction of the surviving bilinear taps may have compatible
    // color. Normalize their energy separately and shorten their memory.
    float confidence = saturate(lampWeight / weight);
    float3 lit = lerp(abs(result.direct.rgb),direct.rgb,min(blend,0.92)*lampTrust*lampTrustScale*confidence);
    result.direct.rgb = tagLamp(min(lit,65504.0),tint);
    float delta = abs(result.direct.a-direct.a);
    bool movingShadow = dynamicScene && !fixedSun;
    float retention = movingShadow ? 0.84 * (1-smoothstep(0.32,0.88,delta)) : 0.92;
    float count = lerp(1,age,trust);
    if (dynamicScene && trajectory.w > 0) {
        // A narrow solar penumbra can cross a moving receiver within a
        // centimeter. The broad indirect field decorrelates more slowly.
        retention = 0.84 * (1-smoothstep(0.17,0.69,delta))*exp2(-trajectory.w*120);
    }
    if (movingSource || (dynamicScene && trajectory.w > 0)) {
        // Approximate effective diffuse samples from the sum of squared
        // weights. The previous estimate had age-1 samples before this
        // update, each scaled by diffuseBlend. A long sequence of weak
        // reuses must not masquerade as 48 independent observations.
        float fresh = 1-diffuseBlend;
        count = clamp(rcp(fresh*fresh + diffuseBlend*diffuseBlend/max(1.0,age-1)),1,48);
    }
    // The projected receiver can be stationary while its penumbra
    // sweeps across the entire solar disk. Bound the mean angular age
    // of an exponential average to at most 0.06 disk radii.
    retention = min(retention, 0.92 / (1 + 16 * solarTravel()));
    if (movingShadow) retention = min(retention,0.24);
    if (camera.debug != 44 && camera.debug != sunReferenceView)
        result.direct.a = lerp(result.direct.a, direct.a, min(blend,retention));
    if (predict) distanceCode = lerp(distanceCode,previousCode,min(.5,blend));
    result.guide.w = round(count) + distanceCode;
    return result;
}

#ifdef COSMIC_STRIDE
struct FilterOutput {
    float4 diffuse : SV_Target0;
    float4 glossy : SV_Target1;
#if COSMIC_STRIDE == 1
    float4 direct : SV_Target2;
#endif
};

float4 diffuseAt(int3 p) {
#if COSMIC_STRIDE == 1
    return diffuseMoments(stableDiffuse.Load(p));
#elif COSMIC_STRIDE == 4
    return diffuseMoments(diffuseImage.Load(p));
#else
    return diffuseMoments(tempDiffuse.Load(p));
#endif
}

float4 glossyAt(int3 p) {
#if COSMIC_STRIDE == 1
    return glossyMoments(stableGlossy.Load(p));
#elif COSMIC_STRIDE == 4
    return glossyMoments(glossyImage.Load(p));
#else
    return glossyMoments(tempGlossy.Load(p));
#endif
}

// The temporal second moment is propagated alongside the signal. Broad
// radiance gradients stop filtering once temporal confidence is high.
float2 luminanceStats(float4 value) {
    float l = brightness(value.rgb);
    return float2(l,max(0,value.a-l*l));
}

float radianceWeight(float2 center, float4 other, float count, float inverseAge) {
    float2 sample = luminanceStats(other);
    float la = center.x, lb = sample.x;
    float sigma = sqrt((center.y + sample.y)*inverseAge);
    float scale = 0.06 * (la + lb) + sigma * 2.5 + 0.0001;
    return lerp(1, exp2(-abs(la - lb) / scale), saturate((count - 1) * 0.16));
}

[shader("fragment")]
FilterOutput waveletPS(float4 position : SV_Position) {
    int3 p = int3(int2(position.xy), 0);
    float4 guide = lightGuide.Load(p);
    if (guide.x <= 0) return (FilterOutput)0;

    const int stride = COSMIC_STRIDE;
    // Stay on the 5x5 cubic spline through each preset's startup.
    // Balanced keeps its twelve independent frames before any spatial
    // sharing. Wider passes keep the 3x3 binomial kernel.
    const int radius = stride <= 2 ? 2 : 1;
    uint warmup = camera.raySamples == 1 ? 12u : 4u;
    bool compact = radius == 2 && (camera.flags & 3u) == 3u && camera.raySamples <= 2 && camera.phase >= warmup;
    float2 uv = position.xy * camera.texel;
    float4 farPoint = mul(camera.inverseViewProjection, float4(uv * 2 - 1, 0, 1));
    float3 ray = parallelCamera() ? cameraForward() : farPoint.xyz - view.eyeTime.xyz * farPoint.w;
    float3 face = decodeNormal(guide.yz);
    float3 n = decodeNormal(normalImage.Load(p).xy);
    float4 material = surfaceImage.Load(p);
    float rough = roughness(material);
    float age = floor(guide.w);
    // Retire distant taps gradually as the fixed-pixel estimate converges.
    // Recently revealed surfaces retain the full spatial support.
    float spacing = (camera.flags & 4u) != 0 ? lerp(1,1.0/stride,smoothstep(8,24,age)) : 1;
    float width = (parallelCamera() ? 1 : guide.x) * camera.texel.y * 2 / length(view.viewProjection[1].xyz);
    float ao = camera.ambientEnabled != 0 ? ambientImage.Load(p).x : 1;
    float4 centerD = diffuseAt(p), centerS = glossyAt(p);
    float4 diffuse = centerD, glossy = centerS;
    float weightD = 1, weightS = 1;
#if COSMIC_STRIDE == 1
    float4 centerL = stableLocal.Load(p);
    uint3 tint = asuint(centerL.rgb)&0x80000000u;
    centerL.rgb = abs(centerL.rgb);
    float4 direct = centerL;
    float2 weightL = 1;
#endif
    float3 axisX = mul(camera.inverseViewProjection, float4(camera.texel.x * 2, 0, 0, 0)).xyz;
    float3 axisY = mul(camera.inverseViewProjection, float4(0, camera.texel.y * 2, 0, 0)).xyz;

    // Project the depth slope and pixel increments into the center's
    // tangent plane once. Neighbor depths only need a scalar multiply-add.
    float invWidth = rcp(max(0.00025, width * (1.25 + 0.25 * stride)));
    float3 planeAxis = float3(dot(face,axisX),dot(face,axisY),dot(face,ray))*invWidth;
    float normalScale = 3 / (0.002 + square(square(rough)));
    float2 statsD = luminanceStats(centerD), statsS = luminanceStats(centerS);
    bool wet = material.z > 0 && !sheetKind(round(material.w*255));
    // Constrain the glossy support by the projected GGX cone. A narrow
    // highlight often fits in one pixel at low resolution. Let it use
    // wider taps at higher resolution or on a rougher coat. Keep a full
    // first pass for denoising and spatial support on a fresh cut.
    float sharp = wet && (camera.flags & 5u) == 5u ? 1-smoothstep(0.12,0.38,rough) : 0;
    float support = 1;
    if (stride > 1 && sharp > 0) {
        float code = frac(guide.w);
        float distance = 3*code/max(0.001,0.875-code);
        float radiusPixels = square(rough)*distance*guide.x / max(1e-6,width*(guide.x+distance));
        support = lerp(1, smoothstep(0.65*stride,1.5*stride,radiusPixels),sharp);
    }
    const uint side = 2*radius+1;
    const uint taps = side*side-1;
    // Constant offsets and kernel factors let the texture unit issue taps
    // without waiting on the guide tests of the preceding neighbor.
    int2 maxPixel = int2(round(rcp(camera.texel)))-1;
    [unroll] for (uint index = 0; index < taps; ++index) {
        uint tap = index;
        tap += tap >= taps/2 ? 1u : 0u;
        int x = int(tap % side) - radius, y = int(tap / side) - radius;
        // Uniform across the screen. The unrolled outer taps have no
        // varying predicates and can skip their source reads together.
        if (compact && abs(x)+abs(y)>2) continue;
        int2 offset = int2(x,y) * stride;
        // Issue independent inputs together before the guide tests.
        // Out-of-image taps read a legal texel and get zero weight.
        int2 at = p.xy + offset;
        int3 q = int3(clamp(at,0,maxPixel),0);
        float4 other = lightGuide.Load(q);
        float dz = other.x - guide.x;
        float plane = planeAxis.z*dz + dot(planeAxis.xy,float2(offset))*(parallelCamera() ? 1 : other.x);
        float alignment = saturate(dot(face, decodeNormal(other.yz)));
        bool valid = all(q.xy == at) && other.x > 0 && abs(dz) <= 16*stride*width &&
                     alignment >= 0.6 && abs(plane) <= 2.5;
        float2 kernel = abs(float2(x,y));
        float2 factor = radius == 1 ? (1 - 0.5 * kernel) :
            select(kernel < 0.5, float2(1), select(kernel < 1.5, float2(4.0/6.0), float2(1.0/6.0)));
        // Center / axis / diagonal / outer axis have weights 4,4,2,1
        // over 32. Both the striped and checkerboard Nyquist response
        // vanish before edge rejection. A center-only pixel stays exact.
        float spatial = compact ? (x*y != 0 ? 0.5 : abs(x+y)==2 ? 0.25 : 1) : factor.x * factor.y;
        float common = spatial * exp2(-1.5 * plane * plane - 10 * (1 - alignment));
        common = valid ? common : 0;
        float3 otherN = decodeNormal(normalImage.Load(q).xy);
        float smooth = saturate(dot(n, otherN));
        float contact = camera.ambientEnabled != 0 ? ambientImage.Load(q).x : 1;
        float w = common * exp2(-4 * abs(ao - contact)) * spacing;
        float4 a = diffuseAt(q);
        float count = min(age, floor(other.w));
        float inverseAge = rcp(max(1.0,count));
        float wd = w * (0.25 + 0.75 * smooth * smooth) * radianceWeight(statsD, a, count, inverseAge);
        diffuse += wd * a;
        weightD += wd;

        float4 b = glossyAt(q);
        float4 neighbor = surfaceImage.Load(q);
        float otherRough = roughness(neighbor);
        float hitChange = abs(frac(guide.w) - frac(other.w));
        float normalWeight = 1 - smooth;
        if (wet && neighbor.z > 0 && !sheetKind(round(neighbor.w*255)))
            normalWeight = lerp(1-alignment, normalWeight, square(grid[0].film.w));
        float glossyEdge = normalWeight * normalScale;
        glossyEdge += abs(neighbor.z - material.z)*5;
        glossyEdge += abs(otherRough - rough) * 6 + (hitChange * 6 + 0.25 * stride) * square(1 - rough);
        // With a 0.75 EMA the variance of the running mean corresponds
        // to (1+a)/(1-a) = 7 independent samples at steady state.
        float glossInv = lerp(inverseAge,max(inverseAge,1.0/7.0),sharp);
        float ws = w * support * exp2(-glossyEdge) * radianceWeight(statsS, b, count, glossInv);
        glossy += ws * b;
        weightS += ws;
#if COSMIC_STRIDE == 1
        float4 l = stableLocal.Load(q);
        bool match = sameLampTint(l.rgb,tint);
        l.rgb = abs(l.rgb);
        float difference = abs(l.a - centerL.a);
        float wsun = common * exp2(-difference * (2 + 8 * saturate(count / 8)));
        float lampDifference = abs(brightness(l.rgb) - brightness(centerL.rgb));
        float lampScale = brightness(l.rgb) + brightness(centerL.rgb) + 0.0001;
        float wlamp = common * smooth * smooth * exp2(-2 * lampDifference / lampScale);
        if (!match) wlamp = 0;
        direct += float4(l.rgb * wlamp, l.a * wsun);
        weightL += float2(wlamp, wsun);
#endif
    }

    FilterOutput result;
    result.diffuse = packDiffuseHistory(diffuse / weightD);
    result.glossy = packGlossy(glossy / weightS);
#if COSMIC_STRIDE == 1
    result.direct = direct / weightL.xxxy;
    if (camera.debug == 44 || camera.debug == sunReferenceView) result.direct.a = centerL.a;
#endif
    return result;
}
#endif
