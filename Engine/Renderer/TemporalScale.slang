#include "TemporalAA.slang"

// Color history is sampled in display coordinates. The current view is
// jittered in render pixels. Keep accumulated coverage and motion separate
// from linear depth, which the lens and shutter still need at display size.
[[vk::binding(6,0)]] Texture2D<float4> priorState;
struct Reconstructed {
    float4 color : SV_Target0;
    float4 state : SV_Target1; // effective weight, log luminance, velocity
};

float sceneLog(float3 c) { return log2(max(1e-6,dot(c,float3(0.2126,0.7152,0.0722)))); }

// Continuous reconstruction at a reset or disocclusion. Use a compact
// radial Lanczos-2 approximation with the negative lobe attenuated at
// diagonals. The reprojection bounds will further limit ringing.
float spatialKernel(float r2) {
    r2 = min(4.0,r2);
    float lobe = 1.0-0.25*r2;
    return lobe*lobe*(1-r2)*rcp(1+0.38*r2);
}

// The dome is evaluated on the unjittered grid and integrates the projected
// solar disk over every input pixel. A box overlap preserves even a disk
// smaller than a single input pixel at a non-integral scale.
float3 resampleDome(float2 pixel, float2 ratio, int2 limit) {
    float2 left = pixel - 0.5*ratio;
    int2 cell = int2(floor(left));
    float2 mix = saturate((float2(cell)+1-left)/ratio);
    float3 c = 0;
    [unroll] for (int j = 0; j < 4; ++j) {
        int2 d = int2(j&1,j>>1);
        float2 w = select(d==0,mix,1-mix);
        float3 rgb = currentHDR.Load(int3(clamp(cell+d,0,limit),0)).rgb;
        c += w.x*w.y*rgb;
    }
    return c;
}

[shader("fragment")]
Reconstructed temporalScalePS(float4 position : SV_Position) {
    float2 uv = position.xy * taa.texel;
    float2 ratio = taa.sourceSize*taa.texel;
    float2 pixel = uv*taa.sourceSize;
    float2 target = pixel + taa.jitter;
    int2 limit = int2(taa.sourceSize)-1;
    int2 origin = int2(floor(target));
    int2 anchor = clamp(origin,0,limit);
    float4 center = currentHDR.Load(int3(anchor,0));
    float depth = depthBuffer.Load(int3(anchor,0));

    float3 sum = 0, second = 0, low = 1e5, high = -1e5;
    float3 interpolation = 0, signal = 0;
    float normalization = 0, mass = 0;
    float2 left, right;
    pixelWeights(target-float2(origin)-0.5,ratio,left,right);
    float2 axes[3] = {left,1-left-right,right};
    float3 area = 0;
    float nearest = -1;
    int2 source = anchor;
    // At low render scales each frame samples only part of an output
    // pixel. Weight a contribution by its actual distance in display pixels.
    // The local interpolation supplies missing data until coverage builds up.
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 q = origin + int2(x,y);
            int2 p = clamp(q,0,limit);
            float3 color = currentHDR.Load(int3(p,0)).rgb;
            float3 v = bounded(color);
            sum += v;
            second += v*v;
            low = min(low,v);
            high = max(high,v);
            float2 d = (float2(q)+0.5)-target;
            float f = spatialKernel(dot(d,d));
            interpolation += f*v;
            area += color*(axes[x+1].x*axes[y+1].y);
            normalization += f;
            float2 distance = d/ratio;
            float w = exp2(-6.40*dot(distance,distance));
            signal += w*color;
            mass += w;
            float z = depthBuffer.Load(int3(p,0));
            if (z > nearest) { nearest = z; source = p; }
        }
    }

    Reconstructed result;
    float2 srcUV = (float2(anchor)+0.5)/taa.sourceSize;
    float4 prior = mul(taa.previousFromCurrent,float4(srcUV*2-1,depth,1));
    float4 flow = velocity.Load(int3(anchor,0));
    float action = depth > 0 && taa.phase > 0 ? surfaceMotion(flow,srcUV,prior) : 0;
    if (nearest <= 0) {
        float3 sky = resampleDome(pixel,ratio,limit);
        result.color = float4(cameraColor(sky),center.a);
        result.state = float4(1,sceneLog(sky),0,0);
        return result;
    }

    float3 spatial = unbounded(clamp(interpolation / max(0.01,normalization),low,high));
    // When coverage is sparse an independently moving surface needs
    // a current footprint even where the history lookup is rejected.
    spatial = lerp(spatial,area,action);
    float3 value = signal/max(0.0001,mass);
    result.color = float4(cameraColor(spatial),center.a);
    result.state = float4(max(0.15,mass),sceneLog(value),0,0);
    if (taa.phase == 0 || taa.gain < 1.0/16.0 || taa.gain > 16.0) return result;

    // Use the surface actually represented by this sample. At a sky edge
    // the nearest opaque velocity is the only one with a valid trajectory.
    if (depth > 0) source = anchor;
    float4 trajectory = depth > 0 ? flow : velocity.Load(int3(source,0));
    float overlay = overlayAge(anchor);
    float age = latestAge(-trajectory.w,overlay);
    bool refine = depth > 0 && age > 0 && taa.stationary > 0 &&
                  taa.textureResponse > 0 && taa.textureResponse < 1;
    float decalResponse = overlay == 1 && !refine ? taa.textureResponse : 0;
    if (decalResponse == 1) return result;
    trajectory.w = max(0,trajectory.w);
    float2 raw = trajectory.xy;
    float2 motion = raw+(taa.jitter-taa.priorJitter)/taa.sourceSize;
    float2 historyUV = uv+motion;
    if (any(historyUV < 0) || any(historyUV >= 1)) return result;
    if (movedOverlay(uv,historyUV)) return result;
    float2 motionPixels = motion/taa.texel;
    result.state.zw = clamp(motionPixels,-65000,65000);

    if (!refine && (depth > 0 ? trajectory.z : prior.w) <= 0) return result;
    int2 last = clamp(int2(historyUV/taa.texel),0,int2(round(rcp(taa.texel)))-1);
    float4 state = priorState.Load(int3(last,0));
    float4 oldPixel = priorHDR.SampleLevel((float2(last)+0.5)*taa.texel,0);
    float expected = depth > 0 && trajectory.w > 0 ? trajectory.z : center.a*prior.w;
    float gap = abs(oldPixel.a-expected)/max(0.025,expected*0.025);
    float pixels = length(motionPixels);
    float movement = smoothstep(0.02,0.4,pixels);
    float depthReject = smoothstep(0.6,2.4,gap) * (taa.sceneMotion != 0 ? 1 : saturate(pixels));
    float speedChange = length(state.zw-motionPixels);
    float motionReject = smoothstep(1.6,6.0,speedChange)*movement;
    float reject = max(depthReject,motionReject);
    if (reject > 0.995 || state.x <= 0) return result;

    float3 avg = sum/9;
    float3 stddev = sqrt(max(0,second/9 - avg*avg));
    float3 rgb = reconstruct(historyUV);
    // Repeated fractional reprojecting attenuates the upper spatial
    // frequencies. Recover some of that loss where the sample is moving
    // between texel centers, then apply the same neighborhood bounds.
    float2 phase = frac(historyUV/taa.texel - 0.5);
    float2 amount = 4*phase*(1-phase);
    float3 h0 = priorHDR.SampleLevel(historyUV+float2(taa.texel.x,0),0).rgb;
    float3 h1 = priorHDR.SampleLevel(historyUV-float2(taa.texel.x,0),0).rgb;
    float3 h2 = priorHDR.SampleLevel(historyUV+float2(0,taa.texel.y),0).rgb;
    float3 h3 = priorHDR.SampleLevel(historyUV-float2(0,taa.texel.y),0).rgb;
    float3 diff = amount.x*(rgb-0.5*taa.gain*(h0+h1)) + amount.y*(rgb-0.5*taa.gain*(h2+h3));
    rgb = max(0,rgb+0.08*movement*clamp(diff,-0.75*rgb,0.75*rgb));
    float3 old = bounded(rgb);
    float sigma = lerp(2.6,2.1,movement)+action*0.6;
    float3 padding = stddev*lerp(0.20,0.03,movement)+0.0001;
    float3 a = max(low,avg-sigma*stddev)-padding;
    float3 b = min(high,avg+sigma*stddev)+padding;
    bool clipped = any(old<a) || any(old>b);
    float3 safe = clipped ? unbounded(clipColor(old,a,b)) : rgb;
    // A luminance discontinuity far outside local variation can be a
    // newly visible specular feature even when the depth is continuous.
    float logDelta = abs(sceneLog(spatial)-state.y-log2(taa.gain));
    float disagreement = smoothstep(0.5,2.5,logDelta);
    float reactive = clipped ? disagreement : disagreement*saturate(0.5-2*stddev.x);
    float still = taa.stationary > 0 ? 1 : 0;
    float instability = max(reject,0.23*reactive*(1-still));
    // At rest on a moving frame, a jittered low-resolution footprint
    // can miss a thin stationary feature entirely. Keep its accumulated
    // color unless the current neighborhood contradicts that history.
    if (taa.sceneMotion != 0 && depth > 0 && age <= 0 && trajectory.w == 0 &&
        pixels < .003 && length(state.zw) < .003 && gap < .6) {
        float excursion = max(0,max(low.x-old.x,old.x-high.x));
        float conflict = smoothstep(.07,.25,excursion);
        safe = lerp(oldPixel.rgb*taa.gain,safe,conflict);
        instability *= conflict;
    }
    safe = lerp(safe,oldPixel.rgb*taa.gain,still);
    float scale = ratio.x*ratio.y;
    float capacity = still > 0 ? 64*scale : lerp(6*scale,0.7+1.6*scale,movement);
    if (refine) capacity = min(capacity,scale*(textureCount(age)-1));
    float keep = min(state.x,capacity)*(1-instability);
    float contribution = lerp(mass,max(0.05,mass),max(instability,movement));
    float3 sample = lerp(value,spatial,max(instability,movement*(0.7-0.5*saturate(mass*1.15))));
    float fraction = contribution / max(1e-6,keep+contribution);
    sample = lerp(sample,area,action);
    fraction = lerp(fraction,movingFraction(area,old.x),action);
    float sun = shadowChange(anchor,trajectory.xy);
    sample = lerp(sample,area,sun);
    // Keep sample confidence consistent with the shorter actual history.
    float response = max(sun,decalResponse);
    if (response > fraction) {
        keep = contribution*(1-response)/max(response,1e-6);
        fraction = response;
    }
    float3 color = lerp(safe,sample,fraction);
    result.color = float4(cameraColor(color),center.a);
    result.state.xy = float2(keep+contribution,sceneLog(color));
    return result;
}
