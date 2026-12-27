// One set of pushes for the culling, shadow and G-buffer stages. Distances are meters.
struct View {
    float3 eye; float angle;
    float3 right; float scaleX;
    float3 up; float scaleY;
    float3 forward; float nearClip;
    float farClip; uint drawCount; uint shadows; uint padding;
};
[[vk::push_constant]] ConstantBuffer<View> camera;

struct Bounds {
    float3 center; float radius;
    uint first; uint count; uint pad0; uint pad1;
};
struct Command {
    uint vertexCount; uint instanceCount; uint firstVertex; uint firstInstance;
};
[[vk::binding(0,0)]] StructuredBuffer<Bounds> bounds;
[[vk::binding(1,0)]] RWStructuredBuffer<Command> commands;

[shader("compute")]
[numthreads(64,1,1)]
void cullMain(uint index : SV_DispatchThreadID) {
    if (index >= camera.drawCount) return;
    Bounds b = bounds[index];
    float3 v = b.center - camera.eye;
    float z = dot(v, camera.forward);
    float2 s = float2(camera.scaleX, camera.scaleY);
    float2 xy = float2(dot(v, camera.right), dot(v, camera.up));
    bool visible = z + b.radius >= camera.nearClip && z - b.radius <= camera.farClip
        && all(abs(xy) * s <= z + b.radius * sqrt(1 + s * s));
    Command draw = { b.count, visible ? 1u : 0u, b.first, 0 };
    commands[index] = draw;
}

struct Vertex {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 material;
    [[vk::location(3)]] uint id;
    [[vk::location(4)]] float3 pivot;
    [[vk::location(5)]] float moving;
};

struct Varying {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 world;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 material;
    [[vk::location(3)]] nointerpolation uint id;
};

float3 turn(float3 p, float moving) {
    float s, c;
    sincos(moving * camera.angle, s, c);
    return float3(c * p.x + s * p.z, p.y, c * p.z - s * p.x);
}

float3 positionOf(Vertex v) {
    return v.moving > 0 ? v.pivot + turn(v.position - v.pivot, v.moving) : v.position;
}

static const float3 towardLight = normalize(float3(-0.74, -0.55, 1.0));
static const float3 lightRight = normalize(cross(-towardLight, float3(0,0,1)));
static const float3 lightUp = cross(lightRight, -towardLight);

float3 lightPoint(float3 p) {
    return float3(dot(p, lightRight) / 8.0, -dot(p, lightUp) / 8.0,
                  0.5 - dot(p, towardLight) / 32.0);
}

[shader("vertex")]
float4 shadowMain(Vertex v) : SV_Position {
    return float4(lightPoint(positionOf(v)), 1.0);
}

[shader("vertex")]
Varying vertexMain(Vertex v) {
    Varying result;
    result.world = positionOf(v);
    result.normal = turn(v.normal, v.moving);
    result.material = v.material;
    result.id = v.id;
    float3 rel = result.world - camera.eye;
    float z = dot(rel, camera.forward);
    float depth = camera.farClip * (z - camera.nearClip) / (camera.farClip - camera.nearClip);
    result.position = float4(dot(rel, camera.right) * camera.scaleX,
                             -dot(rel, camera.up) * camera.scaleY, depth, z);
    return result;
}

[[vk::binding(2,0)]] Texture2D<float> shadowMap;
[[vk::binding(3,0)]] SamplerComparisonState shadowSampler;

float sunVisibility(float3 p, float3 n) {
    float3 projected = lightPoint(p + n * 0.007);
    if (camera.shadows == 0 || any(abs(projected.xy) > 0.995)) return 1.0;
    float2 uv = projected.xy * 0.5 + 0.5;
    float sum = 0.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            sum += shadowMap.SampleCmpLevelZero(shadowSampler, uv + float2(i,j) / 2048.0, projected.z - 0.00035);
        }
    }
    return sum / 9.0;
}

float grid(float2 xy) {
    float2 footprint = max(fwidth(xy), 0.0001);
    float2 distance = abs(frac(xy + 0.5) - 0.5);
    float2 lines = 1.0 - smoothstep(float2(0), footprint + 0.004, distance);
    lines *= saturate(0.012 / footprint);
    return max(lines.x, lines.y);
}

float3 terrain(float3 p, float3 n, float3 base) {
    float3 weights = pow(abs(n), 4.0);
    weights /= max(0.0001, dot(weights, float3(1)));
    float major = dot(weights, float3(grid(p.yz), grid(p.zx), grid(p.xy)));
    float3 fine = p * 5.0;
    float minor = dot(weights, float3(grid(fine.yz), grid(fine.zx), grid(fine.xy)));
    float fade = 1.0 - smoothstep(3.0, 15.0, length(p));
    return base * (0.32 + 0.68 * fade) + float3(0.13,0.2,0.22) * fade * (major + 0.27 * minor);
}

struct Output {
    float4 color : SV_Target0;
    uint id : SV_Target1;
    float4 albedoRoughness : SV_Target2;
    float4 normals : SV_Target3;
    float4 lighting : SV_Target4;
};

float3 encode(float3 linearValue) {
    float3 x = saturate(linearValue);
    return select(x <= 0.0031308, 12.92 * x, 1.055 * pow(x, 1.0 / 2.4) - 0.055);
}

[shader("fragment")]
Output pixelMain(Varying input) {
    float3 n = normalize(input.normal);
    float3 v = normalize(camera.eye - input.world);
    float3 base = input.material.rgb;
    if (input.id == 1) base = terrain(input.world, n, base);
    float rough = input.material.a;
    float shadow = sunVisibility(input.world, n);
    float diffuse = saturate(dot(n, towardLight)) * shadow;
    float3 hemi = lerp(float3(0.18, 0.119, 0.087), float3(0.345, 0.46, 0.54), n.z * 0.5 + 0.5);
    float3 irradiance = hemi + diffuse * float3(0.874,0.726,0.53);
    float highlight = pow(saturate(dot(n, normalize(towardLight + v))), 8 + 120 * (1 - rough));
    float specular = (1 - rough) * (0.34 * highlight * shadow + 0.12 * pow(1 - saturate(dot(n, v)), 4.0));
    float3 lit = base * irradiance + specular;
    float fog = smoothstep(14.0, 34.0, length(camera.eye - input.world));
    lit = lerp(lit, float3(0.01,0.029,0.05), fog);
    Output o;
    o.color = float4(encode(lit), 1);
    o.id = input.id;
    o.albedoRoughness = float4(encode(base), rough);
    o.normals = float4(n * 0.5 + 0.5, 1);
    o.lighting = float4(encode(irradiance * 0.65), 1);
    return o;
}
