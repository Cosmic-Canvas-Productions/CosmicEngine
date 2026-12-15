// Example replacement for the renderer's version 1 display pass.
[[vk::binding(0, 0)]] Sampler2D<float4> hdrImage;
struct Display {
    float2 texel;
    uint manualGamma;
    float tanHalfFov;
};
[[vk::push_constant]] ConstantBuffer<Display> display;

struct ScreenVertex {
    float4 position : SV_Position;
    float2 uv;
};

[shader("fragment")]
float4 luminancePS(ScreenVertex input) : SV_Target {
    float3 rgb = hdrImage.SampleLevel(input.uv, 0).rgb;
    float y = max(0.0, dot(rgb, float3(0.2126, 0.7152, 0.0722)));
    y = y / (1.0 + y);
    if (display.manualGamma != 0)
        y = y <= 0.0031308 ? 12.92 * y : 1.055 * pow(y, 1.0 / 2.4) - 0.055;
    return float4(y, y, y, 1);
}
