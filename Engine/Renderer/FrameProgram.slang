#include "CameraColor.slang"

// CFX v1 is validated on load. The final RGB result is composited like a
// normal lens image. The alpha channel keeps the axial sensor depth.
struct Instruction {
    uint op, first, second, third;
    float4 value;
};
struct Parameters {
    float2 texel;
    float seconds, delta;
    float nearClip, farClip;
    uint count, history;
};
[[vk::push_constant]] ConstantBuffer<Parameters> frame;
[[vk::binding(0,0)]] Sampler2D<float4> sensor;
[[vk::binding(1,0)]] Sampler2D<float4> previous;
[[vk::binding(2,0)]] StructuredBuffer<Instruction> program;

float4 readScene(float2 uv) {
    float4 sample=sensor.SampleLevel(saturate(uv),0);
    sample.w=isfinite(sample.w) ? sample.w : frame.farClip;
    return sample;
}

float4 readHistory(float2 uv) {
    if (frame.history==0) return readScene(uv);
    return previous.SampleLevel(saturate(uv),0);
}

[shader("fragment")]
float4 frameProgramPS(float2 uv : TEXCOORD0) : SV_Target {
    float4 values[64];
    float4 source=readScene(uv);
    values[0]=source;
    float4 value=0;
    [loop] for (uint i=0;i<frame.count;++i) {
        Instruction node=program[i];
        float4 a=values[node.first], b=values[node.second], c=values[node.third];
        switch (node.op) {
        case 0: value=node.value; break;
        case 1: value=source; break;
        case 2: value=source.w; break;
        case 3: value=readHistory(uv); break;
        case 4: value=float4(uv,0,1); break;
        case 5: value=float4(frame.texel,0,0); break;
        case 6: value=frame.seconds; break;
        case 7: value=frame.delta; break;
        case 8: value=float(frame.history); break;
        case 9: value=frame.nearClip; break;
        case 10: value=frame.farClip; break;
        case 11: value=readScene(a.xy); break;
        case 12: value=readHistory(a.xy); break;
        case 13: value=abs(a); break;
        case 14: value=saturate(a); break;
        case 15: value=sin(a); break;
        case 16: value=cos(a); break;
        case 17: value=a+b; break;
        case 18: value=a-b; break;
        case 19: value=a*b; break;
        case 20: value=select(b==0,0,a/b); break;
        case 21: value=min(a,b); break;
        case 22: value=max(a,b); break;
        case 23: value=dot(a.rgb,b.rgb); break;
        case 24: value=pow(max(0,a),b); break;
        case 25: value=step(a,b); break;
        case 26: value=lerp(a,b,c); break;
        case 27: value=select(a==b,step(a,c),smoothstep(a,b,c)); break;
        default: value=0; break;
        }
        value=select(isfinite(value),value,0);
        values[i]=value;
    }
    return float4(cameraColor(value.rgb),source.w);
}
