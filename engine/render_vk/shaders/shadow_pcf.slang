[[vk::binding(2,0)]] Texture2D<float> shadowMap;
[[vk::binding(3,0)]] SamplerComparisonState shadowSampler;

float3 lightRight() { return normalize(cross(-camera.towardLight, float3(0,0,1))); }

// Enclose the entire 64 m cube for arbitrary sun elevations. Use the same
// conversion in the caster projection and the receiver-plane correction.
float depthScale() { return terrainEnabled(1) ? 1.0 / 112 : 1.0 / 32; }

float3 lightPoint(float3 p) {
    float3 right = lightRight();
    float3 up = cross(right, -camera.towardLight);
    // Same signed integer centre for shadow, main and mirror passes.
    float2 snap = float2(int(camera.shadows << 8) >> 24, int(camera.shadows) >> 24);
    float2 xy = float2(dot(p,right),-dot(p,up)) / camera.shadowRadius - snap * (2.0/2048);
    return float3(xy, .5 - dot(p, camera.towardLight) * depthScale());
}

float sunVisibility(float3 p, float3 geometric) {
    if (camera.shadows == 0) return 1;
    float3 l = camera.towardLight;
    // A receiver cannot see the sun below its own geometric horizon.
    // PCF depth bias alone can leak light through a zero-thickness sheet.
    if (dot(geometric, l) <= 0) return 0;
    float texel = 2 * camera.shadowRadius / 2048;
    float cosine = saturate(dot(geometric, l));
    float sine = sqrt(saturate(1 - cosine * cosine));
    float3 q = lightPoint(p + geometric * (texel * (.35 + .85 * sine)));
    if (any(abs(q.xy) > .994) || q.z <= 0 || q.z >= 1) return 1;
    float2 uv = q.xy * .5 + .5;
    float3 right = lightRight();
    // Offset each comparison along the receiver plane. Keep grazing slopes bounded.
    float2 slope = float2(dot(geometric, right), -dot(geometric, cross(right, -l))) / max(cosine, .2);
    float bias = texel * (.24 + .62 * min(3.0, sine / max(cosine, .1)));
    float sum = 0;
    [unroll] for (int i = 0; i < 16; ++i) {
        float a = i * 2.39996323;
        float2 offset = float2(cos(a), sin(a)) * sqrt((i + .5) / 16) * 2.1;
        float compare = q.z + (dot(offset, slope) * texel - bias) * depthScale();
        sum += shadowMap.SampleCmpLevelZero(shadowSampler, uv + offset / 2048.0, compare);
    }
    return sum / 16.0;
}
