#pragma once

// Shared read-only access to the single 3D GPU wind field (m/s in rgb, shelter factor in a).
// Binding 58 is the linear clamped sampler (U/V/W clamp-to-edge).
[[vk::binding(58,0)]] SamplerState windClampSampler;
[[vk::binding(70,0)]] Texture3D<float4> windVolume;
[[vk::binding(73,0)]] StructuredBuffer<float4> windSchedule;

bool gpuWindEnabled() {
    return (asuint(windSchedule[1].w) & 1u) != 0u;
}

bool groundPackEnabled() {
    return (asuint(windSchedule[1].w) & 4u) != 0u;
}

float2 gpuWindPrevailing() {
    return windSchedule[5].xy;
}

float gpuWindTime() {
    return windSchedule[0].w;
}

// One hardware trilinear lookup into the 64x64x16 RGBA16F GPU wind volume.
// Returns float4(ux_m_s, uy_m_s, uz_m_s, shelter_factor).
float4 sampleWindVolume(float3 worldPos) {
    if (!gpuWindEnabled()) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float3 uvw = saturate((worldPos - windSchedule[0].xyz) * windSchedule[1].xyz);
    return windVolume.SampleLevel(windClampSampler, uvw, 0);
}
