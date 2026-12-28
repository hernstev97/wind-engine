// Matches PackedGrassInstance, std430 stride 64. One primary shoot per
// stable root. All its tillers share the same ground frame and wind sample.
struct Blade {
    float3 anchor; float yaw;
    float3 ground; float height;
    float2 bend; float2 lay;
    float depth; uint seed; uint id; uint reserved;
};

[[vk::binding(27,0)]] StructuredBuffer<Blade> blades;
[[vk::binding(38,0)]] StructuredBuffer<float2> bends;

Blade animatedBlade(uint index) {
    Blade blade = blades[index];
    blade.bend = bends[index];
    return blade;
}
