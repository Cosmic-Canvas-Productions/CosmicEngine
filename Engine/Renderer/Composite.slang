struct ScreenVertex {
    float4 position : SV_Position;
    float2 uv;
};

[shader("vertex")]
ScreenVertex fullscreenVS(uint id : SV_VulkanVertexID) {
    ScreenVertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * 2 - 1, 0, 1);
    return output;
}

[[vk::binding(0, 0)]] Sampler2D<float4> hdrImage;
[[vk::binding(1, 0)]] StructuredBuffer<uint> colors;
struct Display {
    float2 texel;
    uint manualGamma;
    float tanHalfFov;
    uint toneMap;
    uint colorChart;
    float scale;
    float aspect; // Negative for a parallel gate.
    float farClip;
};
[[vk::push_constant]] ConstantBuffer<Display> display;

float3 sampleHdr(float2 uv) {
    return hdrImage.SampleLevel(uv, 0).rgb;
}

float3 viewPoint(float2 uv) {
    float z = hdrImage.SampleLevel(uv, 0).a;
    float2 xy = (uv * 2 - 1) * float2(abs(display.aspect), 1);
    return float3(xy * display.tanHalfFov * (display.aspect < 0 ? 1 : z),z);
}

// Use the nearest depth difference on each axis to avoid crossing silhouettes.
float contactOcclusion(float2 uv) {
    float3 p = viewPoint(uv);
    if (p.z >= display.farClip) return 1;
    float2 step = display.texel;
    // A wider central difference suppresses half-float depth quantization on flat stone.
    float2 span = 3.0 * step;
    float3 left = p - viewPoint(uv - float2(span.x, 0));
    float3 right = viewPoint(uv + float2(span.x, 0)) - p;
    float3 up = p - viewPoint(uv - float2(0, span.y));
    float3 down = viewPoint(uv + float2(0, span.y)) - p;
    float3 dx = abs(left.z - right.z) < 0.004 * p.z ? left + right :
        (abs(left.z) < abs(right.z) ? left : right);
    float3 dy = abs(up.z - down.z) < 0.004 * p.z ? up + down :
        (abs(up.z) < abs(down.z) ? up : down);
    float3 n = cross(dy, dx);
    n *= rsqrt(max(dot(n, n), 1.0e-18));
    float scale = display.aspect < 0 ? 1 : p.z;
    float radius = min(70.0, 0.38 / (step.y * scale * display.tanHalfFov));
    if (radius < 1) return 1;
    float ao = 0;
    float angle = 6.283185 * frac(dot(floor(uv / step), float2(0.25, 0.5)));
    [unroll] for (int i = 0; i < 24; ++i) {
        float a = angle + i * 2.399963;
        float t = (i + 1) / 24.0;
        float2 offset = round(float2(cos(a), sin(a)) * (2.0 + radius * t * t));
        float3 delta = viewPoint(uv + step * offset) - p;
        float d2 = max(dot(delta, delta), 1.0e-6);
        ao += saturate((dot(n, delta) - p.z * 0.0007) * rsqrt(d2) - 0.11) * saturate(1.0 - d2 / 0.58);
    }
    return max(0.32, 1.0 - ao * (2.6 / 24.0));
}

[shader("fragment")]
float4 inspectPS(ScreenVertex input) : SV_Target {
    float3 x = saturate(sampleHdr(input.uv));
    if (display.manualGamma != 0)
        x = select(x <= 0.0031308, 12.92 * x, 1.055 * pow(x, 1.0 / 2.4) - 0.055);
    return float4(x, 1);
}

// The table stores sRGB codes for two OCIO views on a log-shaped Rec.709 grid.
float3 unpackColor(uint index) {
    uint entry = colors[index];
    return float3(uint3(entry, entry >> 10, entry >> 20) & 1023u) / 1023.0;
}

void orderAxis(inout float a, inout float b, inout uint sa, inout uint sb) {
    if (b > a) {
        float t = a; a = b; b = t;
        uint u = sa; sa = sb; sb = u;
    }
}

float3 displayCode(float3 x) {
    float3 point = min(log2(1 + x * 64) * (96.0 / 22.0), 96.0);
    uint3 low = min(uint3(point), 95u);
    float3 w = point - float3(low);
    uint base = display.toneMap * (97 * 97 * 97) + low.x + 97 * low.y + (97 * 97) * low.z;
    // Sort the fractional coordinates to select the enclosing tetrahedron.
    uint sx = 1, sy = 97, sz = 97 * 97;
    float a = w.x, b = w.y, c = w.z;
    orderAxis(a, b, sx, sy);
    orderAxis(b, c, sy, sz);
    orderAxis(a, b, sx, sy);
    float3 p = unpackColor(base);
    float3 q = unpackColor(base + sx);
    float3 r = unpackColor(base + sx + sy);
    float3 s = unpackColor(base + sx + sy + sz);
    return p + (q-p)*a + (r-q)*b + (s-r)*c;
}

float4 transformDisplay(float3 color) {
    float3 x = max(color, 0.0);
    if (display.toneMap < 2) {
        x = saturate(displayCode(x));
        // Undo the display encoding only when the attachment will encode on write.
        if (display.manualGamma == 0)
            x = select(x <= 0.04045, x / 12.92, pow((x + 0.055) / 1.055, 2.4));
    } else {
        if (display.toneMap == 2)
            x = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
        x = saturate(x);
        if (display.manualGamma != 0)
            x = select(x <= 0.0031308, 12.92 * x, 1.055 * pow(x, 1.0 / 2.4) - 0.055);
    }
    return float4(x, 1);
}

float3 chart(float2 uv) {
    static const float3 patches[8] = {
        float3(1), float3(1,0,0), float3(0,1,0), float3(0,0,1),
        float3(0,1,1), float3(1,0,1), float3(1,1,0), float3(1,0.32,0.06)
    };
    uint column = uint(uv.x * 64);
    float value = column == 0 ? 0 : 0.18 * exp2((float(column)-32)*0.5);
    return patches[min(uint(uv.y * 8), 7u)] * value;
}

float4 composite(ScreenVertex input, bool forward) {
    float2 uv = input.uv;
    if (display.colorChart != 0) return transformDisplay(chart(uv));
    float3 color = sampleHdr(uv) * display.scale;
    if (forward && display.tanHalfFov > 0) color *= contactOcclusion(uv);

    return transformDisplay(color);
}

[shader("fragment")]
float4 compositePS(ScreenVertex input) : SV_Target { return composite(input, true); }

[shader("fragment")]
float4 deferredCompositePS(ScreenVertex input) : SV_Target { return composite(input, false); }
