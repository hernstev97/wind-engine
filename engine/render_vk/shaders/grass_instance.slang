// Matches PackedGrassInstance, std430 stride 64. One primary shoot per
// stable root. All its tillers, herbs and blossoms share one ground frame.
struct Blade {
    float3 anchor; float yaw;
    float3 ground; float height;
    float2 bend; float2 lay;
    float depth; uint seed; uint id; uint reserved;
};

struct Frustum {
    float4 planes[6];
    float3 eye; float rangeSquared;
    uint count; uint blocks; uint vertices; uint lodMask;
    float detailSquared; uint detailVertices; uint capture; uint ringFade;
};

[[vk::binding(27,0)]] StructuredBuffer<Blade> blades;
[[vk::binding(38,0)]] StructuredBuffer<float2> bends;
[[vk::binding(29,0)]] StructuredBuffer<Frustum> frusta;

Blade animatedBlade(uint index) {
    Blade blade = blades[index];
    blade.bend = bends[index];
    return blade;
}

float ringFadeWeight(float3 anchor, float3 eye, uint packedFade) {
    uint endCm = packedFade >> 16;
    if (endCm == 0) return 1.0;
    float startM = float(packedFade & 65535u) * 0.01;
    float endM = float(endCm) * 0.01;
    float dist = length(anchor.xy - eye.xy);
    return 1.0 - smoothstep(startM, max(startM + 0.01, endM), dist);
}
