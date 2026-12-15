// The source has already passed through its own lens, exposure and
// display transform. A hardware sRGB target decodes and re-encodes
// naturally. With an unorm swapchain both images carry display codes.
[[vk::binding(0,0)]] Sampler2D<float4> cameraImage;

struct Layer {
    float2 extent;
    float border;
    uint manualGamma;
    float3 color;
    uint unused;
};
[[vk::push_constant]] ConstantBuffer<Layer> layer;

struct ScreenVertex {
    float4 position : SV_Position;
    float2 uv;
};

[shader("fragment")]
float4 viewportPS(ScreenVertex input) : SV_Target {
    float2 distance = min(input.uv,1-input.uv)*layer.extent;
    if (min(distance.x,distance.y) < layer.border) {
        float3 c = layer.color;
        if (layer.manualGamma != 0)
            c = select(c <= 0.0031308,12.92*c,1.055*pow(c,1.0/2.4)-0.055);
        return float4(c,1);
    }
    return cameraImage.SampleLevel(input.uv,0);
}
