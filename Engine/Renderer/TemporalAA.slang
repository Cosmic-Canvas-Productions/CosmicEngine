#include "CameraColor.slang"

struct TemporalView {
    float4x4 previousFromCurrent;
    float2 texel;
    float2 jitter;
    float2 priorJitter;
    float gain;
    uint phase;
    float2 sourceSize;
    uint stationary;
    uint sceneMotion;
    float shadowResponse;
    float textureResponse; // 0 inactive, 1 instant capture, otherwise the new sample weight
    uint decals;
    uint overlayRegion;
};
[[vk::push_constant]] ConstantBuffer<TemporalView> taa;
[[vk::binding(0,0)]] Texture2D<float4> currentHDR;
[[vk::binding(1,0)]] Sampler2D<float4> priorHDR;
[[vk::binding(2,0)]] Texture2D<float4> velocity;
[[vk::binding(3,0)]] Texture2D<float> depthBuffer;
[[vk::binding(4,0)]] Texture2D<float4> currentSun;
[[vk::binding(5,0)]] Texture2D<float4> priorSun;
[[vk::binding(7,0)]] Texture2D<float> decalSamples;

// The depth and velocity under a moving transparent surface describe
// its background. Reject history both where it is fetched and where
// the current overlay may cover a different part of the background.
bool movedOverlay(float2 uv, float2 historyUV) {
    if (taa.overlayRegion == 0) return false;
    float4 rect = float4((uint4(taa.overlayRegion) >> uint4(0,8,16,24)) & 255u) * (1.0/255.0);
    return (all(uv >= rect.xy) && all(uv <= rect.zw)) ||
           (all(historyUV >= rect.xy) && all(historyUV <= rect.zw));
}

// A marked sample represents a changed overlay in front of this receiver.
// 255 means uncovered. One is the first frame with the new texture pair.
float overlayAge(int2 p) {
    if (taa.decals == 0) return 255;
    return round(255*decalSamples.Load(int3(p,0)));
}

float latestAge(float opaque, float overlay) {
    if (overlay > 64) return opaque;
    return opaque > 0 ? min(opaque,overlay) : overlay;
}

// In a locked shot, moving from one complete texture to another is
// independent of geometric visibility. Keep a little prior color for
// about three time constants, then let the running mean grow again.
// A blocking request replaces the old sample on the first observation.
float textureCount(float age) {
    if (taa.textureResponse >= 1) return age;
    float window = rcp(max(0.01,taa.textureResponse));
    return window+max(0,age-3*window);
}

// Both visibility histories are on the jittered raster grid. Follow the
// receiver, including both jitters. A partial disk identifies a moving
// edge even on frames when the two estimates happen to agree.
float shadowChange(int2 pixel, float2 motion) {
    if (taa.shadowResponse == 0) return 0;
    int2 prev = clamp(int2(float2(pixel)+0.5+motion*taa.sourceSize),0,int2(taa.sourceSize)-1);
    float a = saturate(currentSun.Load(int3(pixel,0)).a);
    float b = saturate(priorSun.Load(int3(prev,0)).a);
    float edge = a*(1-a) + b*(1-b) + abs(a-b);
    return 0.95 * taa.shadowResponse * smoothstep(0.001,0.08,edge);
}

// Catmull-Rom history reconstruction using a bilinear sample for the two
// central weights on each axis. Clamp the negative lobes to the current
// neighborhood later, in bounded luminance/chroma coordinates.
float3 reconstruct(float2 uv) {
    float2 pos = uv / taa.texel;
    float2 center = floor(pos - 0.5) + 0.5;
    float2 t = pos - center;
    float2 a = t * (-0.5 + t * (1 - 0.5 * t));
    float2 b = 1 + t * t * (-2.5 + 1.5 * t);
    float2 c = t * (0.5 + t * (2 - 1.5 * t));
    float2 d = t * t * (-0.5 + 0.5 * t);
    float2 middle = b + c;
    float2 coordinates[3] = {center - 1, center + c / middle, center + 2};
    float2 weights[3] = {a, middle, d};
    float3 result = 0;
    [unroll] for (int j = 0; j < 3; ++j) {
        [unroll] for (int i = 0; i < 3; ++i) {
            float2 q = float2(coordinates[i].x, coordinates[j].y) * taa.texel;
            result += weights[i].x * weights[j].y * priorHDR.SampleLevel(q, 0).rgb;
        }
    }
    return max(0, result * taa.gain);
}

float3 bounded(float3 rgb) {
    float luma = dot(rgb, float3(0.25, 0.5, 0.25));
    return float3(luma, 0.5 * (rgb.r - rgb.b), rgb.g - luma) / (1 + luma);
}
float3 unbounded(float3 v) {
    return max(0, float3(v.x+v.y-v.z, v.x+v.z, v.x-v.y-v.z)) / max(1-v.x, 1e-5);
}

// Linear resampling lets a small, very bright emitter spill into a
// neighboring dark pixel for several frames. Around exposed highlights
// use the positive bilinear taps, with less weight for history dissimilar
// to the current footprint. Evaluate the distance in bounded luminance
// and blend the original radiances, preserving the color of each tap.
float3 reprojectColor(float2 uv, float highlight, float guide) {
    float3 regular = 0;
    if (highlight < 1) regular = reconstruct(uv);
    if (highlight <= 0) return regular;
    float2 pos = uv / taa.texel - 0.5;
    float2 base = floor(pos);
    float2 t = pos-base;
    float3 sum = 0;
    float total = 0;
    [unroll] for (int j = 0; j < 2; ++j) {
        [unroll] for (int i = 0; i < 2; ++i) {
            float2 tap = float2(i,j);
            float2 axes = lerp(1-t,t,tap);
            float2 q = (base+tap+0.5)*taa.texel;
            float3 value = priorHDR.SampleLevel(q,0).rgb*taa.gain;
            float distance = abs(bounded(value).x-guide);
            float weight = axes.x*axes.y/(0.01+distance);
            sum += weight*value;
            total += weight;
        }
    }
    return lerp(regular,sum/total,highlight);
}

float3 clipColor(float3 history, float3 low, float3 high) {
    float3 middle = 0.5 * (low + high);
    float3 radius = max(0.5 * (high - low), 0.00005);
    float3 relative = abs(history - middle) / radius;
    float scale = max(relative.x, max(relative.y, relative.z));
    return middle + (history - middle) / max(1.0, scale);
}

// Integrate a piecewise linear reconstruction over each axis of the
// output pixel, in render texels. The two outer weights come from the
// triangular areas either side of the nearest tap. Mix 3/4 of that integral
// with 1/4 of the point reconstruction for detail. The weights stay
// nonnegative and sum to one at any jitter and render scale.
void pixelWeights(float2 offset, float2 width, out float2 left, out float2 right) {
    float2 w = max(0,0.5*width-abs(offset));
    float2 area = 0.375*w*w/width;
    left = max(-offset,0)+area;
    right = max(offset,0)+area;
}

// Estimate independent motion in output pixels. Remove projected
// camera motion, including jitter, then account for travel along the
// view ray using world displacement and the previous linear depth.
float surfaceMotion(float4 trajectory, float2 uv, float4 prior) {
    if (taa.sceneMotion == 0 || trajectory.w <= 0) return 0;
    float2 camera = prior.xy/max(1e-6,prior.w)*0.5+0.5-uv;
    float projected = length((trajectory.xy-camera)/taa.texel);
    float travel = trajectory.w/max(1e-4,trajectory.z*taa.texel.y);
    return saturate(1-exp2(-2.7*projected-2.5*travel));
}

// A rotating or deforming surface can change incident light even if
// the same point reprojects at the expected depth. Compare in bounded
// luma for robustness, then apply the weight to the linear HDR samples.
float movingFraction(float3 area, float priorLuma) {
    float conflict = smoothstep(0.025,0.16,abs(bounded(area).x-priorLuma));
    return lerp(0.6,0.92,conflict);
}

// Mitchell reconstruction with a modest negative lobe. Re-centering
// jittered samples is most useful where history is short-lived.
float cubic(float x) {
    x = abs(x);
    return x < 1 ? ((8.625*x - 14.4375)*x*x + 5.875) / 6.0 :
                   (((-2.875*x + 14.4375)*x - 23.25)*x + 11.75) / 6.0;
}

// Integrate a piecewise bilinear reconstruction over the pixel area on
// the centered cut sample. The 1D integral is [1/8, 3/4, 1/8]. Express
// it as reciprocal exchanges to conserve HDR flux, even on image edges.
// Sky texels already integrate the exact area of the solar disk.
float3 cutColor(int2 pixel, float3 center) {
    int2 limit = int2(round(rcp(taa.texel))) - 1;
    float3 value = center;
    bool surface = depthBuffer.Load(int3(pixel,0)) > 0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            if (i == 0 && j == 0) continue;
            int2 q = pixel + int2(i,j);
            if (any(q < 0) || any(q > limit)) continue;
            float w = (i == 0 || j == 0) ? (6.0/64.0) : (1.0/64.0);
            float3 other = currentHDR.Load(int3(q,0)).rgb;
            if (surface && depthBuffer.Load(int3(q,0)) > 0)
                value += w*(other-center);
        }
    }
    return max(0,value);
}

// Reversed Z. Keep the same top-left tie break at equal depths.
int2 closestPixel(int2 pixel, int2 limit, out float nearest) {
    nearest = -1;
    int2 source = pixel;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 q = clamp(pixel + int2(i,j), int2(0), limit);
            float z = depthBuffer.Load(int3(q,0));
            if (z > nearest) { nearest = z; source = q; }
        }
    }
    return source;
}

[shader("fragment")]
float4 temporalAAPS(float4 position : SV_Position) : SV_Target {
    int2 pixel = int2(position.xy);
    float4 current = currentHDR.Load(int3(pixel,0));
    if (taa.phase == 0 || taa.gain > 16 || taa.gain < 1.0/16.0)
        return float4(cameraColor(cutColor(pixel,current.rgb)),current.a);

    // The camera, all opaque and blended draws and the incident lighting
    // are unchanged. Jitter integrates real subpixel coverage, including
    // thin silhouettes and highlights missing from this frame's 3x3 box.
    // Avoid cubic resampling and clipping of the stationary running mean.
    if (taa.stationary > 0) {
        float3 old = priorHDR.SampleLevel(position.xy * taa.texel,0).rgb * taa.gain;
        float count = min(64.0,float(taa.stationary)+1);
        if (taa.textureResponse > 0) {
            float age = latestAge(-velocity.Load(int3(pixel,0)).w,overlayAge(pixel));
            if (age > 0) count = min(count,textureCount(age));
        }
        float weight = rcp(count);
        return float4(cameraColor(lerp(old,current.rgb,weight)),current.a);
    }

    // A changed overlay still sits on the same moving receiver. Preserve
    // valid reprojection and clip the old color to the new neighborhood.
    // The local texture response bounds the time spent on stale detail.
    float decalResponse = overlayAge(pixel) == 1 ? taa.textureResponse : 0;
    int2 limit = int2(round(rcp(taa.texel))) - 1;
    float3 sum = 0, second = 0, low = 1e6, high = -1e6;
    float2 left, right;
    pixelWeights(taa.jitter,1,left,right);
    float2 axes[3] = {left,1-left-right,right};
    float3 estimate = 0, area = 0;
    float total = 0;
    float nearDepth = 1e30, farDepth = 0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 q = clamp(pixel + int2(i,j), int2(0), limit);
            float4 value = currentHDR.Load(int3(q,0));
            nearDepth = min(nearDepth,value.a);
            farDepth = max(farDepth,value.a);
            float3 color = bounded(value.rgb);
            sum += color;
            second += color * color;
            low = min(low, color);
            high = max(high, color);
            float2 d = float2(i,j) - taa.jitter;
            float weight = cubic(d.x) * cubic(d.y);
            estimate += weight * color;
            area += value.rgb*(axes[i+1].x*axes[j+1].y);
            total += weight;
        }
    }
    // Sky rays are unjittered and the solar disk already integrates
    // over the pixel. Re-filter only where geometry can occlude it.
    float z = depthBuffer.Load(int3(pixel,0));
    int2 source = pixel;
    if (z == 0) {
        float nearest;
        source = closestPixel(pixel,limit,nearest);
        if (nearest == 0) return current;
    }
    float3 mean = sum / 9;
    float3 sigma = sqrt(max(second / 9 - mean*mean, 0));
    float2 uv = position.xy * taa.texel;
    float4 previous = mul(taa.previousFromCurrent, float4(uv * 2 - 1, z, 1));
    // Reproject the current surface. Borrow foreground motion for the
    // exposed background immediately outside the silhouette.
    float4 trajectory = velocity.Load(int3(source,0));
    float2 motion = trajectory.xy;
    // Velocity includes the two jittered projections. History is resolved
    // on the unjittered grid, so remove both offsets from the lookup.
    motion += (taa.jitter - taa.priorJitter) * taa.texel;
    float2 historyUV = uv + motion;
    if ((z > 0 ? trajectory.z : previous.w) <= 0 || any(historyUV < 0) || any(historyUV >= 1)) return current;

    if (movedOverlay(uv,historyUV)) return current;
    float speed = length(motion / taa.texel);
    float oldZ = priorHDR.SampleLevel((floor(historyUV / taa.texel) + 0.5) * taa.texel, 0).a;
    // The vertex path supplies prior axial depth for both projection types.
    float expected = z > 0 ? trajectory.z : current.a * previous.w;
    float mismatch = abs(oldZ - expected) / max(0.02, expected * 0.025);
    // On a locked camera, an uncovered background has zero speed. Use
    // foreground motion and the local depth interval to distinguish it
    // from a stationary silhouette sampled at a new subpixel offset.
    if (taa.sceneMotion != 0 && speed < 0.003 && trajectory.w == 0 &&
        (high.x-low.x > 0.135 || mismatch > 1.4)) {
        bool inside = oldZ >= nearDepth*0.965 && oldZ <= farDepth*1.035;
        if (mismatch > 1.4) {
            if (!inside) return current;
            float nearest;
            int2 foreground = z == 0 ? source : closestPixel(pixel,limit,nearest);
            if (velocity.Load(int3(foreground,0)).w > 0) return current;
        }
        float3 rgb = priorHDR.SampleLevel(uv,0).rgb * taa.gain;
        float oldY = bounded(rgb).x;
        float excursion = max(0,max(low.x-oldY,oldY-high.x));
        float react = smoothstep(0.07,0.25,excursion);
        float gain = max(rcp(float(taa.phase)+1),lerp(0.08,0.85,react));
        float sun = shadowChange(pixel,trajectory.xy);
        float3 fresh = lerp(current.rgb,area,sun);
        return float4(cameraColor(lerp(rgb,fresh,max(max(sun,gain),decalResponse))),current.a);
    }
    float movement = saturate(speed / 3);
    float action = z > 0 ? surfaceMotion(trajectory,uv,previous) : 0;
    float rejection = smoothstep(0.7, 2.5, mismatch) * (taa.sceneMotion != 0 ? 1 : saturate(speed * 0.9));
    float3 center = clamp(estimate/total,low,high);
    float3 spatial = unbounded(center);
    float guide = lerp(bounded(current.rgb).x,center.x,0.25);
    float sourceHighlight = smoothstep(0.50,0.86,high.x);
    float3 oldRGB = reprojectColor(historyUV,speed > 0 ? sourceHighlight : 0,guide);
    float3 old = bounded(oldRGB);
    float expand = lerp(2.5, 1.5, movement) + 0.6*action;
    low = max(low, mean - expand*sigma);
    high = min(high, mean + expand*sigma);
    float3 tolerance = lerp(0.08, 0.01, movement) * sigma + 0.00004;
    float3 history = clipColor(old, low - tolerance, high + tolerance);

    // Keep a point sample on still surfaces. The jitter sequence itself
    // integrates the subpixels. In motion, re-center some current detail.
    // The clipping space is nonlinear. Blend the actual exposed energy so
    // bright subpixels retain their contribution to the pixel average.
    // The inverse of a filtered bounded highlight is too dark. Where
    // the cubic footprint supports the bright side, integrate in linear
    // light with nonnegative weights. Retain the cubic fit in shadows.
    float highlight = smoothstep(0.50,0.86,high.x);
    float coverage = saturate((center.x-low.x)/max(0.001,high.x-low.x));
    float support = highlight*smoothstep(0.12,0.48,coverage);
    spatial = lerp(spatial,lerp(area,current.rgb,0.22),support);
    float3 sample = lerp(current.rgb, spatial, movement);
    float fraction = max(rcp(float(taa.phase) + 1), lerp(0.065, 0.48, movement));
    sample = lerp(sample,area,action);
    fraction = lerp(fraction,movingFraction(area,old.x),action);
    // The solar term can move over an otherwise stationary surface.
    // Reconstruct a current footprint wherever that shortens history.
    float sun = shadowChange(pixel,trajectory.xy);
    sample = lerp(sample,area,sun);
    fraction = lerp(max(max(fraction,sun),decalResponse), 1, rejection);
    // For bright highlights the inverse of the bounded transform is
    // ill-conditioned. Preserve the exact color of unclipped history.
    float3 historyRGB = all(old >= low - tolerance) && all(old <= high + tolerance)
                      ? oldRGB : unbounded(history);
    // On the dim side of a moving highlight, reject traces of the old
    // source quickly. Its supported interior can integrate for longer.
    fraction = lerp(fraction,1,movement*highlight*(0.9-0.5*support));
    float soft = 5 * (1-highlight) * (1-action) * movement * smoothstep(0.25, 0.7, high.x - low.x);
    float oldWeight = (1 - fraction) / (1 + soft * dot(historyRGB, float3(0.25,0.5,0.25)));
    float newWeight = fraction / (1 + soft * dot(sample, float3(0.25,0.5,0.25)));
    return float4(cameraColor(lerp(historyRGB, sample, newWeight / (newWeight + oldWeight))), current.a);
}
