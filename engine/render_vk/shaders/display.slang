// Quarter resolution top level, smaller levels stacked in the right column.
// Clamp each tap inside its own rectangle, including for odd render extents.
[[vk::binding(58,0)]] SamplerState postSampler;
[[vk::binding(60,0)]] Texture2D<float4> pyramid;
[[vk::binding(62,0)]] StructuredBuffer<float> metering;

uint2 mipSize(uint2 size, uint level) {
    return (size + (4u<<level) - 1) >> (2+level);
}
uint2 mipOrigin(uint2 size, uint level) {
    if (level==0) return 0;
    uint y = level > 1 ? mipSize(size,1).y : 0;
    return uint2(mipSize(size,0).x, y + (level>2 ? mipSize(size,2).y : 0));
}
float2 inverseAtlas(uint2 size) {
    return 1.0 / float2(mipSize(size,0)+uint2(mipSize(size,1).x,3));
}

float3 develop(float3 color, uint2 at, uint2 size, bool glow, bool automatic) {
    if (glow) {
        float2 extent = mipSize(size,0);
        float2 pixel = (float2(at)+.5)*(extent/float2(size));
        float2 uv = clamp(pixel,.5,extent-.5)*inverseAtlas(size);
        // A normalized lens point-spread function. Preserve a constant
        // radiance field, including at the frame edges.
        color = lerp(color,pyramid.SampleLevel(postSampler,uv,0).rgb,.038);
    }
    return automatic ? color * metering[0] : color;
}
