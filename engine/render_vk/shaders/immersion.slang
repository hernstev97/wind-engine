// Written once in cullMain after the field reconstruction. Row zero stores
// level, signed eye height, near-plane guard and wet-column validity. Row
// one projects the local triangle onto the near plane (metres, NDC) and stores sediment.
[[vk::binding(67,0)]] StructuredBuffer<float4> immersion;

float nearHeight(uint2 at) {
    float2 ndc = 2*(float2(at)+.5)/float2(imageSize())-1;
    return dot(immersion[1].xyz,float3(ndc,1));
}
