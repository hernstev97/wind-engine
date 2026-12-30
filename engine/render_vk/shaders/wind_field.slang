#include "view.slang"

[[vk::binding(58,0)]] SamplerState clampSampler;
[[vk::binding(69,0)]] RWTexture3D<float4> windVolumeOut;
[[vk::binding(71,0)]] Texture3D<float> windObstacles;
[[vk::binding(72,0)]] Texture2D<float> windGround;
[[vk::binding(73,0)]] StructuredBuffer<float4> windSchedule;
[[vk::binding(74,0)]] RWStructuredBuffer<float4> windProbeOut;

float smooth01(float t) {
    float x = saturate(t);
    return x * x * (3.0 - 2.0 * x);
}

float2 rotateWind(float2 v, float angle) {
    float s, c;
    sincos(angle, s, c);
    return float2(c * v.x - s * v.y, s * v.x + c * v.y);
}

// Evaluates wind::nature::WindField (log-law vertical profile, turning front,
// drifting 3D gusts) attenuated by upwind 3D terrain and 4K rock shelter.
float4 evaluateWind(float3 worldPos) {
    uint flags = asuint(windSchedule[1].w);
    if ((flags & 1u) == 0u) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    bool shelterOn = (flags & 2u) != 0u;
    uint gustCount = (flags >> 8u) & 255u;

    float3 origin = windSchedule[0].xyz;
    float seconds = windSchedule[0].w;
    float3 invSpan = windSchedule[1].xyz;

    float2 uvXY = saturate((worldPos.xy - origin.xy) * invSpan.xy);
    float surfaceZ = windGround.SampleLevel(clampSampler, uvXY, 0);
    float zAgl = max(0.05, worldPos.z - surfaceZ);

    float4 profile = windSchedule[2]; // ref_x, ref_y, ref_z, roughness
    float invLogRef = windSchedule[4].w;
    float logScale = log(1.0 + zAgl / max(1e-5, profile.w)) * invLogRef;

    float2 baseXY = profile.xy * logScale;
    float4 frontA = windSchedule[3]; // anchor_x, anchor_y, delay_x, delay_y
    float4 frontB = windSchedule[4]; // start_s, duration_s, turn_rad, invLogRef
    if (frontB.z != 0.0) {
        float age = seconds - frontB.x - dot(frontA.zw, worldPos.xy - frontA.xy);
        float frac = smooth01(age / max(1e-6, frontB.y));
        baseXY = rotateWind(baseXY, frontB.z * frac);
    }

    float3 flow = float3(baseXY, 0.0);
    for (uint i = 0u; i < gustCount; ++i) {
        float4 g0 = windSchedule[6u + 3u * i]; // center.xyz, radius
        float4 g1 = windSchedule[7u + 3u * i]; // drift.xyz, start_s
        float4 g2 = windSchedule[8u + 3u * i]; // added.xyz, duration_s
        float age = seconds - g1.w;
        if (age <= 0.0 || age >= g2.w) {
            continue;
        }
        float3 gCenter = g0.xyz + age * g1.xyz;
        float3 rel = float3(worldPos.xy - gCenter.xy, zAgl - gCenter.z);
        float r2 = g0.w * g0.w;
        float falloff = 1.0 - dot(rel, rel) / max(1e-8, r2);
        if (falloff <= 0.0) {
            continue;
        }
        float phase = age / g2.w;
        float ramp = smooth01(4.0 * phase) * smooth01(4.0 * (1.0 - phase));
        float weight = logScale * ramp * falloff * falloff;
        flow += weight * g2.xyz;
    }

    float shelter = 1.0;
    float horizSq = dot(flow.xy, flow.xy);
    if (shelterOn && horizSq > 1e-6) {
        float2 wDir = flow.xy * rsqrt(horizSq);
        float peakBlock = 0.0;
        float sumBlock = 0.0;
        [unroll] for (int k = 0; k < 12; ++k) {
            float kf = float(k);
            float dist = 0.55 + 0.85 * kf + 0.045 * kf * kf;
            float2 qxy = worldPos.xy - wDir * dist;
            float2 quv = (qxy - origin.xy) * invSpan.xy;
            if (any(quv < 0.0) || any(quv > 1.0)) {
                continue;
            }
            float z0 = (worldPos.z + 0.08 + 0.17 * dist - origin.z) * invSpan.z;
            float z1 = (worldPos.z + 0.45 + 0.22 * dist - origin.z) * invSpan.z;
            float z2 = (worldPos.z + 1.05 + 0.28 * dist - origin.z) * invSpan.z;
            float o0 = (z0 >= 0.0 && z0 <= 1.0)
                ? windObstacles.SampleLevel(clampSampler, float3(quv, z0), 0) : 0.0;
            float o1 = (z1 >= 0.0 && z1 <= 1.0)
                ? windObstacles.SampleLevel(clampSampler, float3(quv, z1), 0) : 0.0;
            float o2 = (z2 >= 0.0 && z2 <= 1.0)
                ? windObstacles.SampleLevel(clampSampler, float3(quv, z2), 0) : 0.0;
            float occ = max(0.92 * o0, 0.70 * o1 + 0.30 * o2);
            peakBlock = max(peakBlock, occ * exp(-dist * (1.0 / 5.5)));
            sumBlock += occ * exp(-dist * (1.0 / 5.0));
        }
        float block = saturate(max(peakBlock, 0.22 * sumBlock));
        float attenuation = smoothstep(0.22, 0.84, block);
        shelter = clamp(1.0 - 0.60 * attenuation, 0.40, 1.0);
    }

    return float4(flow * shelter, shelter);
}

[shader("compute")]
[numthreads(8, 8, 4)]
void windFieldMain(uint3 tid : SV_DispatchThreadID) {
    uint w, h, d;
    windVolumeOut.GetDimensions(w, h, d);
    if (tid.x < w && tid.y < h && tid.z < d) {
        float3 uvw = (float3(tid) + 0.5) / float3(w, h, d);
        float3 origin = windSchedule[0].xyz;
        float3 span = 1.0 / max(windSchedule[1].xyz, float3(1e-6, 1e-6, 1e-6));
        float3 worldPos = origin + uvw * span;
        windVolumeOut[tid] = evaluateWind(worldPos);
    }
    if (tid.y == 0u && tid.z == 0u) {
        uint probeCount = (asuint(windSchedule[1].w) >> 16u) & 255u;
        if (tid.x < probeCount && tid.x < 16u) {
            float3 probePos = windSchedule[54u + tid.x].xyz;
            windProbeOut[tid.x] = evaluateWind(probePos);
        }
    }
}
