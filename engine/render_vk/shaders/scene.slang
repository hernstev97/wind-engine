#include "view.slang"
#include "shadow_pcf.slang"
#include "sky_hillaire.slang"
#include "pbr_metallic_roughness.slang"

struct Bounds {
    float3 center; float radius;
    uint first; uint count; uint dynamicBall; uint pad1;
};
struct SphereTransform {
    float3 center; float radius;
    float4 rotation;
};
[[vk::binding(25,0)]] StructuredBuffer<SphereTransform> ball;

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
    if (b.dynamicBall != 0) {
        b.center = ball[0].center;
        b.radius = ball[0].radius;
    }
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
    [[vk::location(6)]] float2 uv;
    [[vk::location(7)]] float4 tangent;
    [[vk::location(8)]] float metal;
    [[vk::location(9)]] float emission;
    [[vk::location(10)]] float wetnessOrDepth;
};

struct Varying {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 world;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 material;
    [[vk::location(3)]] nointerpolation uint id;
    [[vk::location(4)]] float2 uv;
    [[vk::location(5)]] float4 tangent;
    [[vk::location(6)]] nointerpolation float metal;
    [[vk::location(7)]] nointerpolation float emission;
    [[vk::location(8)]] centroid float wetnessOrDepth;
};

float3 turn(float3 p, float moving) {
    float s, c;
    sincos(moving * camera.angle, s, c);
    return float3(c * p.x + s * p.z, p.y, c * p.z - s * p.x);
}

float3 rotateBall(float3 point) {
    float4 q = ball[0].rotation;
    return point + 2.0 * cross(q.xyz, cross(q.xyz, point) + q.w * point);
}

float3 positionOf(Vertex v) {
    if (v.moving == -2) return ball[0].center + ball[0].radius * rotateBall(v.position);
    if (v.moving < 0) return v.position + float3(0,camera.travel,0);
    return v.moving > 0 ? v.pivot + turn(v.position - v.pivot, v.moving) : v.position;
}

[shader("vertex")]
float4 shadowMain(Vertex v) : SV_Position {
    return float4(lightPoint(positionOf(v)), 1.0);
}

[shader("vertex")]
Varying vertexMain(Vertex v) {
    Varying result;
    result.world = positionOf(v);
    result.normal = v.moving == -2 ? rotateBall(v.normal) : turn(v.normal, max(v.moving, 0));
    result.uv = v.uv;
    result.tangent = v.tangent;
    result.metal = v.metal;
    result.emission = v.emission;
    result.material = v.material;
    result.id = v.id;
    result.wetnessOrDepth = v.wetnessOrDepth;
    float3 rel = result.world - camera.eye;
    float z = dot(rel, camera.forward);
    float depth = camera.farClip * (z - camera.nearClip) / (camera.farClip - camera.nearClip);
    result.position = float4(dot(rel, camera.right) * camera.scaleX,
                             -dot(rel, camera.up) * camera.scaleY, depth, z);
    return result;
}

float grid(float2 xy) {
    float2 footprint = max(fwidth(xy), 0.0001);
    float2 distance = abs(frac(xy + 0.5) - 0.5);
    float2 lines = 1.0 - smoothstep(float2(0), footprint + 0.004, distance);
    lines *= saturate(0.012 / footprint);
    return max(lines.x, lines.y);
}

float3 calibrationGrid(float3 p, float3 n) {
    float3 base = float3(0.069, 0.13, 0.16);
    float3 weights = pow(abs(n), 4.0);
    weights /= max(0.0001, dot(weights, float3(1)));
    float major = dot(weights, float3(grid(p.yz), grid(p.zx), grid(p.xy)));
    float3 fine = p * 5.0;
    float minor = dot(weights, float3(grid(fine.yz), grid(fine.zx), grid(fine.xy)));
    float fade = 1.0 - smoothstep(3.0, 15.0, length(p));
    return base * (0.32 + 0.68 * fade) + float3(0.13,0.2,0.22) * fade * (major + 0.27 * minor);
}

#include "landscape.slang"

struct Output {
    float4 direct : SV_Target0;
    uint id : SV_Target1;
    float4 albedoRoughness : SV_Target2;
    float4 normals : SV_Target3;
    float4 geometry : SV_Target4;
    float4 indirect : SV_Target5;
};

// The main view and the reflected scene share material evaluation, lighting
// and receiver bias. Only the main view samples the reflection texture.
[[vk::binding(26,0)]] Texture2D<float4> modelColor;

Material surfaceMaterial(Varying input, inout float3 n, bool frontFace, out float wet, out float rock) {
    Material mat = {input.material.rgb, input.material.a, input.metal, n, 1};
    wet = rock = 0;
    if (input.id == 1) {
        if (enabled(1)) mat = groundMaterial(input.world, n);
        else if (terrainEnabled(1)) {
            wet = terrainEnabled(4) ? smoothstep(0, 1, input.wetnessOrDepth) : 0;
            mat.base = landscape(input.world, mat.normal, mat.base, wet, mat.rough, rock);
            if (!enabled(8)) mat.normal = n;
        } else mat.base = calibrationGrid(input.world, n);
    } else if (input.id == 2) {
        mat.base = lake(input.world, input.wetnessOrDepth, mat.normal, mat.base);
        if (!enabled(8)) mat.normal = n;
    } else if (input.tangent.w > 1.5) {
        mat.base *= modelColor.Sample(linearSampler, input.uv).rgb;
    } else if (abs(input.tangent.w) > .5) {
        mat = scanMaterial(input.uv, n, input.tangent);
    }
    if (!frontFace) {
        n = -n;
        mat.normal = -mat.normal;
    }
    return mat;
}

float3 directLight(Varying input, Material mat, float3 n, float3 v, out float shadow) {
    shadow = sunVisibility(input.world, n);
    float3 l = camera.towardLight;
    float3 direct = input.id == 2 ? directBrdf(mat,v,l,waterF0) : directBrdf(mat,v,l);
    direct *= shadow;
    direct *= sunlight[9].rgb;
    // A tangent detail normal must not illuminate the back side of a solid.
    direct *= smoothstep(-.02, .04, dot(n,l));
    return direct + mat.base * input.emission;
}

[shader("fragment")]
float4 reflectionMain(Varying input, bool frontFace : SV_IsFrontFace,
                      out float mirrorDepth : SV_DepthGreaterEqual) : SV_Target0 {
    // LESS rejects the submerged bed. Clear alpha stays zero for sky rays.
    mirrorDepth = input.world.z < camera.mirrorLevel ? 1 : input.position.z;
    float3 n = normalize(input.normal);
    float3 v = normalize(camera.eye - input.world);
    float wet, rock, shadow;
    Material mat = surfaceMaterial(input, n, frontFace, wet, rock);
    float3 direct = directLight(input, mat, n, v, shadow);
    return float4(direct + indirectBrdf(mat,input.world,v) * mat.ao, 1);
}

[shader("fragment")]
Output pixelMain(Varying input, bool frontFace : SV_IsFrontFace) {
    float3 n = normalize(input.normal);
    float3 v = normalize(camera.eye - input.world);
    float wet, rock, shadow;
    Material mat = surfaceMaterial(input, n, frontFace, wet, rock);
    float3 direct = directLight(input, mat, n, v, shadow);
    float3 indirect;
    if (input.id == 2) {
        indirect = lakeEnvironment(input, mat, v, wet);
    } else {
        indirect = indirectBrdf(mat,input.world,v);
    }
    // Measure the command's XY falloff on the visible triangles themselves.
    // fwidth keeps the contour legible on a steep face or distant shoreline.
    if (camera.brushTool != 0) {
        float distance = length(input.world.xy - camera.brushCenter);
        float scale = clamp(fwidth(distance), .00001, .15);
        float edge = min(abs(distance - camera.brushRadius), max(0, distance - 1.5*scale)) / scale;
        if (input.id == 1 || input.id == 2) {
            float3 color = camera.brushTool == 1 ? float3(.04, 4, 2.2)
                         : camera.brushTool == 2 ? float3(5, 1.15, .06) : float3(.08, 2.1, 5);
            float weight = 1 - smoothstep(1.35, 2.35, edge);
            direct = lerp(direct, color * (1-smoothstep(.55, 1.2, edge)), weight);
            indirect *= 1-weight;
        }
    }
    Output o;
    o.direct = float4(direct, 1);
    o.id = input.id;
    // Fixed surface IDs have no placement bits. Keep the two UNORM masks in
    // this sample-zero integer target, independent of geometry, AO and HDR.
    if (terrainEnabled(1) && (input.id == 1 || input.id == 2)) {
        o.id |= uint(round(saturate(wet) * 255)) << 8;
        if (terrainEnabled(2)) o.id |= uint(round(saturate(rock) * 255)) << 16;
    }
    o.albedoRoughness = float4(srgb(mat.base), mat.rough);
    o.normals = float4(mat.normal * .5 + .5, mat.ao);
    o.geometry = float4(n * .5 + .5, shadow);
    o.indirect = float4(indirect, mat.metal);
    return o;
}
