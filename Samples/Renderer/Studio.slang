// Sample-specific material behavior. Match ObjectConstants in the Vulkan mesh pass.
struct ObjectData {
    float4x4 viewProjection;
    float4 rotation;
    float4 translationScale;
    float4 eyeTime;
    float4 material;
};
[[vk::push_constant]] ConstantBuffer<ObjectData> object;

struct Varyings {
    float4 clip : SV_Position;
    float3 world;
    float3 normal;
};

float3 rotate(float4 q, float3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

[shader("vertex")]
Varyings studioVS(float3 position : POSITION, float3 normal : NORMAL) {
    Varyings output;
    output.world = rotate(object.rotation, position * object.translationScale.w) + object.translationScale.xyz;
    output.normal = rotate(object.rotation, normal);
    output.clip = mul(object.viewProjection, float4(output.world, 1));
    return output;
}

float hash(float2 p) {
    float3 t = frac(p.xyx * float3(0.1031, 0.11369, 0.13787));
    t += dot(t, t.yzx + 19.19);
    return frac((t.x + t.y) * t.z);
}

float sparkle(float2 uv, float density) {
    float2 cell = floor(uv);
    float h = hash(cell);
    float2 delta = frac(uv) - 0.25 - float2(hash(cell + 1), hash(cell + 2)) * 0.5;
    return h > density ? exp(-dot(delta, delta) * 102.0) * (0.08 + 1.25 * hash(cell + 5)) : 0;
}

float3 sky(float3 ray) {
    float horizon = exp(-45.0 * pow(abs(ray.y + 0.055), 2));
    float3 haze = lerp(float3(0.012, 0.033, 0.077), float3(0.058, 0.02, 0.039), saturate(ray.x * 2.0));
    float3 result = float3(0.003, 0.007, 0.024) + haze * horizon;
    float2 uv = float2(atan2(ray.x, ray.z), asin(clamp(ray.y, -1.0, 1.0)));
    float stars = sparkle(uv * 103.0, 0.952) + 0.37 * sparkle(uv * 209.0, 0.96);
    return result + float3(0.67, 0.85, 1) * stars * smoothstep(-0.1, 0.1, ray.y);
}

float3 floorColor(float3 p, float3 ray) {
    float2 xy = p.xz;
    float r = length(xy);
    float2 lines = abs(frac(xy * 0.72 + 0.5) - 0.5) / max(fwidth(xy * 0.72), 0.0001);
    float grid = saturate(1.0 - min(lines.x, lines.y));
    float radius = r * 2.0;
    float trace = saturate(1.0 - abs(frac(radius + 0.5) - 0.5) / max(fwidth(radius), 0.00001));
    float3 color = float3(0.008, 0.016, 0.032) + (0.017 * grid + 0.026 * trace) * float3(0.34, 0.68, 0.9);
    color += float3(0.004, 0.098, 0.14) * exp(-abs(r - 1.42) * 5.0);
    color *= smoothstep(1.32, 1.65, r);
    return lerp(color, sky(ray), smoothstep(2.2, 14.0, r));
}

// Analytic area lights in an imaginary studio, reflected by the machined surfaces.
float3 metal(float3 p, float3 n, float3 v, float3 base, float rough) {
    float3 r = reflect(-v, n);
    float3 key = normalize(float3(-0.57, 0.73, 0.46));
    float3 fill = normalize(float3(0.83, 0.37, -0.5));
    float3 edge = normalize(float3(-0.7, 0.09, -0.7));
    float3 light = float3(1.0, 0.84, 0.62) * (0.06 + 0.52 * saturate(dot(n, key)));
    light += float3(0.5, 0.72, 1.0) * (0.15 + 0.36 * n.y * n.y);
    light *= 0.3 + 0.7 * smoothstep(-1.7, -0.4, p.y);
    float power = 22.0 / rough;
    light += float3(6, 4.7, 3.2) * pow(saturate(dot(r, key)), power);
    light += float3(10, 5.1, 2.6) * pow(saturate(dot(r, fill)), 30.0);
    light += float3(2, 5, 8) * pow(saturate(dot(r, edge)), 20.0);
    light += float3(1.7, 2.3, 3.0) * exp(-abs(r.y - 0.52) * 32.0);
    light += float3(1.5, 1.15, 0.8) * exp(-abs(r.x + 0.52) * 38.0);
    float fresnel = pow(1 - saturate(dot(n, v)), 4.0);
    float3 color = lerp(base, float3(0.65), fresnel * 0.68) * light;
    float3 toCore = -normalize(p);
    color += float3(0.02, 0.48, 0.81) * (0.025 + 0.31 * saturate(dot(n, toCore))
             + 1.7 * pow(saturate(dot(r, toCore)), 14.0)) / (0.1 + dot(p, p));
    return color;
}

float3 planet(float3 n, float3 v, float time) {
    float3 q = rotate(float4(0, sin(time * 0.11), 0, cos(time * 0.11)), n);
    float3 p = q * 3.0;
    float band = q.y + 0.35 * q.x;
    [unroll] for (int i = 0; i < 5; ++i) {
        p += 0.52 * sin(p.yzx + time * 0.08 + i);
        p = p.yzx * 1.68;
        band += 0.11 * sin(p.x + p.z) / (1.0 + i);
    }
    float clouds = 0.5 + 0.5 * sin(band * 14.0 + 1.1 * sin(band * 38.0));
    float veins = pow(0.5 + 0.5 * cos(band * 75.0), 6.0);
    float3 color = lerp(float3(0.008, 0.035, 0.21), float3(0.05, 0.86, 1.26), clouds);
    color += veins * float3(0.13, 0.5, 0.66);
    color *= 0.08 + 1.12 * saturate(dot(n, normalize(float3(-0.6, 0.7, 0.4))));
    float rim = 1.0 - saturate(dot(n, v));
    return color + float3(0.16, 2.15, 3.8) * pow(rim, 2.5);
}

[shader("fragment")]
float4 studioPS(Varyings input) : SV_Target {
    float3 n = normalize(input.normal);
    float3 v = normalize(object.eyeTime.xyz - input.world);
    float4 mat = object.material;
    float3 color;
    if (mat.a == 2) color = sky(-v);
    else if (mat.a == 3) color = floorColor(input.world, -v);
    else if (mat.a == 4) color = planet(n, v, object.eyeTime.w);
    else if (mat.a < 0) color = mat.rgb;
    else color = metal(input.world, n, v, mat.rgb, mat.a);
    return float4(color, 1);
}
