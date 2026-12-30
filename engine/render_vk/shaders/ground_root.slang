#pragma once

// Shared 4K meadow-humus relief lookup & color harmonization so scene.slang terrain
// and grass.slang root emergence produce identical albedo and roughness with zero seam.
[[vk::binding(75,0)]] Texture2D<float> groundDisp[4];

float2 groundMacroWarp(float2 p) {
    return float2(sin(p.y * 0.23 + p.x * 0.11) + 0.45 * cos(p.x * 0.41 - p.y * 0.31),
                  cos(p.x * 0.25 - p.y * 0.14) + 0.45 * sin(p.y * 0.37 + p.x * 0.29)) * 0.16;
}

float2 groundMacroUv(float2 uv) {
    return float2(0.8 * uv.x + 0.6 * uv.y, -0.6 * uv.x + 0.8 * uv.y) * 0.29 + float2(0.37, 0.71);
}

// Preserves the photorealistic 4K RGB micro-grain, twigs, clods, and humus crevices of
// forest_floor while gently taming rust-orange autumn leaf spikes so meadow turf and
// woodland valley soil harmonize naturally with WIND-20 grass and 4K boulders.
float3 harmonizeMeadowAlbedo(float3 rawBase, float relief, float macroMod, float3 p, bool valleyMode) {
    float warmExcess = max(0.0, rawBase.r - rawBase.g * 1.18);
    float3 natural = float3(rawBase.r - warmExcess * 0.56,
                            rawBase.g + warmExcess * 0.14,
                            rawBase.b * 0.86);
    float patchA = 0.5 + 0.5 * sin(p.x * 0.16 + p.y * 0.12 + sin(p.y * 0.08) * 1.5);
    float patchB = 0.5 + 0.5 * cos(p.y * 0.19 - p.x * 0.14 + cos(p.x * 0.11) * 1.3);
    float mossMask = smoothstep(0.34, 0.76, relief * 0.56 + patchA * 0.44);
    float creviceAo = 0.64 + 0.48 * relief;

    if (valleyMode) {
        // Rich weathered woodland humus + warm mineral earth + moss pockets matching 4K boulders.
        float3 earthTone = lerp(float3(0.82, 0.70, 0.54), float3(0.56, 0.68, 0.38),
                                mossMask * (0.45 + 0.45 * patchB));
        return natural * earthTone * creviceAo * macroMod * 0.88;
    }
    // Deep, lush meadow humus & cool-mossy turf matching WIND-20 grass blades without yellow halo.
    float3 humusTone = float3(0.38, 0.52, 0.24);
    float3 turfTone  = lerp(float3(0.34, 0.70, 0.23), float3(0.48, 0.76, 0.26), patchB);
    float3 meadowTint = lerp(humusTone, turfTone, mossMask * 0.84);
    return natural * meadowTint * creviceAo * macroMod * 0.86;
}
