// Screen-space coverage is evaluated after exposure, lens effects and
// camera layers. All premultiplied colors use the output blend space.
struct Quad {
    float4 rect;
    float4 clip;
    uint4 colors;  // top, bottom, stroke, kind
    float radius;
    float stroke;
    float fraction;
    uint offset;
    uint4 mask;    // stride, reserved
};
struct Frame {
    float2 inverse;
    uint manualGamma;
    uint unused;
};
[[vk::binding(0,0)]] StructuredBuffer<Quad> controls;
[[vk::binding(1,0)]] ByteAddressBuffer coverage;
[[vk::push_constant]] ConstantBuffer<Frame> frame;

struct UiVertex {
    float4 position : SV_Position;
    nointerpolation float4 rect;
    nointerpolation float4 clip;
    nointerpolation float4 top;
    nointerpolation float4 bottom;
    nointerpolation float4 edge;
    nointerpolation float4 shape;
    nointerpolation uint3 text;
};

float4 premultiplied(uint rgba) {
    float4 c=float4(rgba>>24,(rgba>>16)&255,(rgba>>8)&255,rgba&255)*(1.0/255.0);
    if (frame.manualGamma==0)
        c.rgb=select(c.rgb<=0.04045,c.rgb/12.92,pow((c.rgb+0.055)/1.055,2.4));
    return float4(c.rgb*c.a,c.a);
}

[shader("vertex")]
UiVertex canvasVS(uint v : SV_VulkanVertexID,uint i : SV_VulkanInstanceID) {
    Quad q=controls[i];
    float2 corner=float2((v==1 || v==4 || v==5) ? 1 : 0,(v==2 || v==3 || v==5) ? 1 : 0);
    float padding=q.colors.w==2 ? 0.0 : 1.0;
    float2 lo=max(q.rect.xy-padding,q.clip.xy);
    float2 hi=min(q.rect.xy+q.rect.zw+padding,q.clip.xy+q.clip.zw);
    UiVertex output;
    output.position=float4(lerp(lo,hi,corner)*frame.inverse*2-1,0,1);
    output.rect=q.rect;
    output.clip=float4(q.clip.xy,q.clip.xy+q.clip.zw);
    output.top=premultiplied(q.colors.x);
    output.bottom=premultiplied(q.colors.y);
    output.edge=premultiplied(q.colors.z);
    output.shape=float4(q.radius,q.stroke,q.fraction,0);
    output.text=uint3(q.colors.w,q.offset,q.mask.x);
    return output;
}

float roundedBox(float2 p,float2 halfSize,float radius) {
    float2 d=abs(p)-halfSize+radius;
    return min(max(d.x,d.y),0.0)+length(max(d,0.0))-radius;
}

// Clockwise from twelve o'clock. Use a distance to the closer cap only
// in the missing portion of a partial arc, including sweeps above pi.
float arcDistance(float2 p,float radius,float halfStroke,float fraction) {
    const float tau=6.28318530718;
    float len=length(p);
    if (fraction>=1 || len<0.0001) return abs(len-radius)-halfStroke;
    float angle=atan2(p.x,-p.y);
    float arc=fraction*tau;
    if (angle<0) angle+=tau;
    if (angle<=arc) return abs(len-radius)-halfStroke;
    float2 first=float2(0,-radius);
    float2 last=float2(sin(arc),-cos(arc))*radius;
    return min(length(p-first),length(p-last))-halfStroke;
}

[shader("fragment")]
float4 canvasPS(UiVertex input) : SV_Target {
    float2 pixel=input.position.xy;
    if (any(pixel<input.clip.xy) || any(pixel>=input.clip.zw)) discard;
    float2 local=pixel-input.rect.xy;
    uint kind=input.text.x;
    if (kind==2) {
        if (any(local<0) || any(local>=input.rect.zw)) discard;
        uint address=input.text.y+uint(local.y)*input.text.z+uint(local.x);
        uint word=coverage.Load(address&~3u);
        return input.top*float((word>>(8*(address&3u)))&255u)*(1.0/255.0);
    }
    float2 halfSize=input.rect.zw*0.5;
    float2 p=local-halfSize;
    float4 fill=lerp(input.top,input.bottom,saturate(local.y/input.rect.w));
    if (kind==1) {
        float s=input.shape.y*0.5;
        float radius=min(halfSize.x,halfSize.y)-s;
        return fill*saturate(0.5-arcDistance(p,radius,s,input.shape.z));
    }
    float d=roundedBox(p,halfSize,input.shape.x);
    float outer=saturate(0.5-d);
    float inner=saturate(0.5-d-input.shape.y);
    return input.edge*(outer-inner)+fill*inner;
}
