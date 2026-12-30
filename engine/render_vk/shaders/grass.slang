#include "view.slang"
#include "wind_sample.slang"
#include "ground_root.slang"
#include "shadow_pcf.slang"
#include "sky_hillaire.slang"
#include "scattering.slang"
#include "surface_output.slang"

#include "grass_shape.slang"
[[vk::binding(28,0)]] StructuredBuffer<uint2> visible;
[[vk::binding(45,0)]] Texture2D<float4> riverColor[32];

struct Leaf {
    float4 position : SV_Position;
    [[vk::location(0)]] centroid float3 world;
    [[vk::location(1)]] centroid float3 normal;
    [[vk::location(2)]] centroid float3 uv; // x=side, y=tip, z=signed meters above terrain anchor plane
    [[vk::location(3)]] centroid float3 tint;
    [[vk::location(4)]] nointerpolation uint id;
    [[vk::location(5)]] nointerpolation float4 botanical; // x=kind, y=accent, z=rootAo, w=pressed
    [[vk::location(6)]] nointerpolation float3 rootSoil;
    [[vk::location(7)]] nointerpolation float3 groundNormal;
};

// Matches landscape.slang's exact randomCell + field value noise so grass roots fuse
// seamlessly into the exact soil/turf pixel beneath them.
float landscapeCell(int2 cell) {
    uint2 h = uint2(cell) * uint2(0x9e3779b9u, 0x85ebca6bu);
    h = (h ^ (h.yx >> 16u)) * uint2(0x7feb352du, 0x846ca68bu);
    h ^= h.yx >> 15u;
    return float(h.x & 65535u) * (1.0 / 65535.0);
}

float landscapeField(float2 p) {
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    float2 w = f * f * (3.0 - 2.0 * f);
    float a = landscapeCell(cell);
    float b = landscapeCell(cell + int2(1, 0));
    float c = landscapeCell(cell + int2(0, 1));
    float d = landscapeCell(cell + int2(1, 1));
    return lerp(lerp(a, b, w.x), lerp(c, d, w.x), w.y);
}

float3 meadowGroundColorFast(float2 xy, float3 groundN) {
    float2 q = meadowRot(xy);
    float broad = landscapeField(0.85 * q);
    if (terrainEnabled(1u << 30)) {
        return lerp(float3(0.052, 0.064, 0.032), float3(0.095, 0.110, 0.052), broad);
    }
    float medium = landscapeField(3.43 * xy + 1.7 * broad);
    float detail = 0.34 * medium + 0.33;
    float meadow = smoothstep(0.19, 0.88, 0.56 * broad + 0.44 * detail);
    float3 soil = float3(0.117, 0.161, 0.046);
    float3 grass = soil * lerp(float3(0.38, 0.61, 0.52), float3(1.19, 1.16, 0.83), meadow);
    grass = lerp(grass, float3(0.245, 0.161, 0.079), smoothstep(0.64, 0.82, detail) * 0.7);
    float rock = smoothstep(0.105, 0.235, 1.0 - abs(groundN.z));
    float3 stone = lerp(float3(0.119, 0.129, 0.127), float3(0.418, 0.342, 0.249),
                        smoothstep(0.18, 0.9, broad * 0.43 + detail * 0.57));
    return lerp(grass, stone, rock) * (0.38 + 1.24 * detail);
}

// Exact 5-octave landscape.slang::strata + base color match evaluated only on
// close foreground root pixels (within 5 m) so macro root seams vanish completely.
float3 meadowGroundColorExact(float2 xy, float3 groundN, float pixelWidth, out float soilRough) {
    float2 q = meadowRot(xy);
    float broad = landscapeField(0.85 * q);
    float medium = landscapeField(3.43 * xy + 1.7 * broad);
    float grain = landscapeField(9.71 * q + 1.3 * medium);
    float fines = 0.5;
    float grit = 0.5;
    if (pixelWidth < 0.047)
        fines = lerp(landscapeField(33.7 * xy), 0.5, smoothstep(0.012, 0.047, pixelWidth));
    if (pixelWidth < 0.017)
        grit = lerp(landscapeField(97.0 * q), 0.5, smoothstep(0.003, 0.017, pixelWidth));
    float detail = 0.34 * medium + 0.28 * grain + 0.21 * fines + 0.17 * grit;
    float meadow = smoothstep(0.19, 0.88, 0.56 * broad + 0.44 * detail);
    float3 soil = float3(0.117, 0.161, 0.046);
    float3 grass = soil * lerp(float3(0.38, 0.61, 0.52), float3(1.19, 1.16, 0.83), meadow);
    grass = lerp(grass, float3(0.245, 0.161, 0.079), smoothstep(0.64, 0.82, detail) * 0.7);
    float rock = smoothstep(0.105, 0.235, 1.0 - abs(groundN.z));
    float3 stone = lerp(float3(0.119, 0.129, 0.127), float3(0.418, 0.342, 0.249),
                        smoothstep(0.18, 0.9, broad * 0.43 + detail * 0.57));
    soilRough = 0.91 - 0.17 * rock + 0.11 * (detail - 0.5);
    return lerp(grass, stone, rock) * (0.38 + 1.24 * detail);
}

[shader("vertex")]
Leaf grassVertex(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) {
    uint capacity, stride;
    blades.GetDimensions(capacity, stride);
    Blade blade = animatedBlade(visible[instance + (vertex >= 27 ? capacity : 0)].x);
    float rScale = ringFadeWeight(blade.anchor, frusta[0].eye, frusta[0].ringFade);
    Leaf leaf;
    float2 uv2;
    float2 rootXy;
    float3 rawTint;
    float4 bot;
    float4 gpuWind = sampleWindVolume(blade.anchor + float3(0, 0, blade.height));
    leaf.world = leafPoint(blade, vertex, camera.eye, rScale, leaf.normal, uv2, rawTint, bot, rootXy,
                           gpuWind, gpuWindTime());
    float heightAbove = dot(leaf.world - blade.anchor, blade.ground);
    leaf.uv = float3(uv2, heightAbove);
    leaf.tint = rawTint;
    leaf.id = blade.id;
    float pressed = saturate(blade.depth / blade.height);
    leaf.botanical = float4(bot.x, bot.y, bot.z, pressed);
    uint kVert = uint(clamp(int((vertex + 1) % 9) - 1, 0, 6));
    float3 toEyeV = camera.eye - blade.anchor;
    float distSqV = dot(toEyeV, toEyeV);
    // When the 4K ground pack is active, grassPixel samples the exact mipmapped 4K meadow
    // soil directly on close root pixels (< 10 m) and avoids vertex-shader procedural octaves.
    bool needVertexSoil = !groundPackEnabled() && bot.x < 2.5 && kVert <= 3 && distSqV < 144.0 &&
                          (distSqV >= 25.0 || terrainEnabled(1u << 30));
    leaf.rootSoil = needVertexSoil
                        ? meadowGroundColorFast(rootXy, blade.ground)
                        : (terrainEnabled(1u << 30) ? float3(0.068, 0.084, 0.032)
                                                    : float3(0.084, 0.118, 0.035));
    leaf.groundNormal = blade.ground;

    float3 rel = leaf.world - camera.eye;
    float z = dot(rel, camera.forward);
    float depth = camera.farClip * (z - camera.nearClip) / (camera.farClip - camera.nearClip);
    leaf.position = float4(dot(rel, camera.right) * camera.scaleX,
                           -dot(rel, camera.up) * camera.scaleY, depth, z);
    leaf.position.xy += jitterNdc() * z;
    return leaf;
}

[shader("vertex")]
float4 grassShadow(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) : SV_Position {
    // A caster must not widen with camera distance. Only the main view
    // needs screen-space LOD compensation for subpixel blades.
    Blade blade = animatedBlade(instance);
    float rScale = ringFadeWeight(blade.anchor, frusta[0].eye, frusta[0].ringFade);
    return float4(lightPoint(leafShadowPoint(blade, vertex, rScale)), 1);
}

[shader("fragment")]
Output grassPixel(Leaf leaf) {
    float3 eyeDelta = camera.eye - leaf.world;
    float distSq = dot(eyeDelta, eyeDelta);
    float invDist = rsqrt(max(1e-10, distSq));
    float3 v = eyeDelta * invDist;
    float3 l = camera.towardLight;
    float3 n = normalize(leaf.normal);
    if (dot(n, v) < 0) n = -n;
    float tip = saturate(leaf.uv.y);
    float kind = leaf.botanical.x;
    float accent = leaf.botanical.y;
    float rootAo = leaf.botanical.z;
    float pressed = leaf.botanical.w;

    float3 base = leaf.tint;
    float rough = 0.74;
    float h = leaf.uv.z; // signed meters above local terrain anchor plane
    float rootSoilBlend = 0.0;
    float rootNormBlend = 0.0;
    if (kind < 2.5 && h < 0.095) {
        float soilSpan = kind > 1.5 ? 0.030 : 0.072;
        float normSpan = kind > 1.5 ? 0.042 : 0.095;
        rootSoilBlend = 1.0 - smoothstep(-0.008, soilSpan, h);
        rootNormBlend = 1.0 - smoothstep(-0.008, normSpan, h);
    }
    // Preserve organic micro-AO inside the lower tuft while matching terrain brightness smoothly
    // right across the ground exit line (h ~ 0) so close-ups never exhibit a flat dark root cut.
    float tuftAo = lerp(rootAo, 1.0, smoothstep(0.14, 0.65, tip));
    float cavity = lerp(tuftAo, 0.98, rootSoilBlend);
    float3 scatterTint = float3(1.30, 1.10, 0.42);
    float scatterGain = 1.0;

    if (kind > 2.5) {
        // 3D Wildflower Blossoms (3 = Daisy, 4 = Buttercup, 5 = Wild Clover / Meadow Knapweed).
        float dist = distSq * invDist;
        float farSoft = smoothstep(8.0, 16.0, dist);
        if (kind < 3.5) {
            float u = (tip - 0.5) * 2.0;
            float radial = length(float2(u, leaf.uv.x * 0.64));
            float diskMask = 1.0 - smoothstep(0.30, 0.46 + 0.12 * farSoft, radial);
            float3 disk = lerp(float3(0.60, 0.36, 0.02), float3(0.78, 0.52, 0.03), saturate(radial * 2.2));
            float3 petal = leaf.tint * (0.94 + 0.08 * (1.0 - abs(leaf.uv.x)));
            base = lerp(petal, disk, diskMask);
            base = lerp(base, float3(0.28, 0.31, 0.14), farSoft * 0.55);
            rough = 0.62;
            cavity = lerp(0.78, 1.0, saturate(radial));
            scatterTint = float3(1.22, 1.16, 0.88);
            scatterGain = 0.74;
        } else if (kind < 4.5) {
            float u = (tip - 0.5) * 2.0;
            float radial = length(float2(u, leaf.uv.x * 0.64));
            float centerMask = 1.0 - smoothstep(0.24, 0.46 + 0.10 * farSoft, radial);
            float3 honey = float3(0.64, 0.28, 0.015);
            base = lerp(leaf.tint, honey, centerMask * 0.82);
            base = lerp(base, float3(0.32, 0.28, 0.08), farSoft * 0.48);
            rough = 0.54;
            cavity = lerp(0.78, 1.0, saturate(radial));
            scatterTint = float3(1.38, 1.08, 0.24);
            scatterGain = 0.80;
        } else {
            float calyx = 1.0 - smoothstep(0.05, 0.30, tip);
            float3 calyxCol = float3(0.055, 0.115, 0.032);
            float3 deepViolet = float3(0.20, 0.06, 0.34);
            float3 lilacTip = lerp(float3(0.44, 0.17, 0.56), float3(0.58, 0.20, 0.42), accent);
            float3 floret = lerp(deepViolet, lilacTip, smoothstep(0.20, 0.92, tip));
            floret *= (0.90 + 0.14 * (1.0 - abs(leaf.uv.x)));
            base = lerp(floret, calyxCol, calyx);
            base = lerp(base, float3(0.20, 0.18, 0.18), farSoft * 0.44);
            rough = 0.66;
            cavity = lerp(0.62, 1.0, smoothstep(0.0, 0.72, tip));
            scatterTint = float3(1.18, 0.78, 1.24);
            scatterGain = 0.76;
        }
    } else if (kind > 1.5) {
        // Ground-hugging clover & broad meadow herb leaves.
        float closeDetail = 1.0 - smoothstep(12.25, 81.0, distSq);
        float chevron = exp(-abs(tip - 0.52) * 14.0) * (1.0 - 0.55 * abs(leaf.uv.x)) * closeDetail;
        float midrib = (1.0 - smoothstep(0.0, 0.28, abs(leaf.uv.x))) * 0.12 * closeDetail;
        base = leaf.tint * lerp(float3(0.58, 0.64, 0.56), float3(1.24, 1.22, 0.98), tip);
        base *= (1.0 + 0.22 * chevron + midrib);
        rough = 0.60;
        scatterTint = float3(0.95, 1.32, 0.38);
        scatterGain = 0.84;
    } else if (kind > 0.5) {
        // Tall meadow grass culm transitioning into a golden-olive seed spike (Ähre).
        float earMask = smoothstep(0.56, 0.70, tip);
        float closeDetail = 1.0 - smoothstep(16.0, 121.0, distSq);
        float grain = 0.90 + 0.10 * sin(tip * 48.0 + accent * 6.28) * closeDetail;
        float3 stalkCol = leaf.tint * lerp(float3(0.46, 0.52, 0.44), float3(1.24, 1.18, 0.88), tip);
        float3 earCol = lerp(float3(0.20, 0.19, 0.060), float3(0.37, 0.29, 0.100),
                             saturate((tip - 0.58) * 2.4)) * grain;
        base = lerp(stalkCol, earCol, earMask);
        rough = lerp(0.74, 0.82, earMask);
        scatterTint = lerp(float3(1.30, 1.10, 0.42), float3(1.46, 1.20, 0.40), earMask);
    } else {
        // Meadow grass blade with central crease, optional sun-dried tip, and vertex-blended soil root.
        float crease = 1.0 - 0.12 * abs(leaf.uv.x);
        base = leaf.tint * lerp(float3(0.46, 0.52, 0.44), float3(1.46, 1.36, 1.00), tip) * crease;
        float dryMask = accent * smoothstep(0.66, 0.98, tip);
        base = lerp(base, float3(0.30, 0.23, 0.080), dryMask * 0.72);
        rough = 0.74;
    }

    // Pressed/trampled blades expose their paler dry undersides along the track.
    base = lerp(base, float3(0.235, 0.195, 0.070), 0.75 * pressed);

    // Fuse root-emergence albedo & roughness seamlessly into the exact underlying 4K ground.
    float3 soilBase = leaf.rootSoil;
    float soilRough = 0.89;
    if (rootSoilBlend > 0.001) {
        if (groundPackEnabled() && distSq < 100.0) {
            // Fast 1-plane Z-projected 4K lookup matching ground_blend.slang's exact meadow grade.
            float2 planeP = float2(leaf.world.x, -leaf.world.y);
            float2 uv = (planeP + groundMacroWarp(planeP)) * (1.0 / 2.65);
            float2 dx = ddx(uv), dy = ddy(uv);
            float level = max(0.0, 12.0 + 0.5 * log2(max(1e-12, max(dot(dx, dx), dot(dy, dy)))));
            float3 rawCol = riverColor[8].SampleLevel(linearSampler, uv, level).rgb;
            float dispVal = groundDisp[2].SampleLevel(linearSampler, uv, level);
            float3 mCol = riverColor[8].SampleLevel(linearSampler, groundMacroUv(uv), min(12.0, level + 2.5)).rgb;
            float macroMod = lerp(0.82, 1.20, saturate(dot(mCol, float3(0.299, 0.587, 0.114)) * 3.4));
            soilBase = harmonizeMeadowAlbedo(rawCol, dispVal, macroMod, leaf.world, terrainEnabled(1u << 30));
            soilRough = clamp(lerp(0.84, 0.95, 1.0 - 0.35 * dispVal), 0.76, 0.97);
        } else if (!groundPackEnabled() && distSq < 25.0 && !terrainEnabled(1u << 30)) {
            float pixelWidth = (distSq * invDist) / max(1.0, camera.scaleY * 540.0);
            soilBase = meadowGroundColorExact(leaf.world.xy, leaf.groundNormal, pixelWidth, soilRough);
        }
        base = lerp(base, soilBase, rootSoilBlend);
        rough = lerp(rough, soilRough, rootSoilBlend);
    }

    // Blend shading/geometry normals toward +groundNormal AFTER the double-sided blade normal flip
    // so back-facing blades never invert the terrain normal into -Z at soil contact.
    float3 normal, geomN;
    if (rootNormBlend > 0.001) {
        float rootLift = 1.0 - rootNormBlend;
        float3 bladeN = normalize(n + float3(0, 0, 0.58 * rootLift));
        float3 bladeGeomN = normalize(n + float3(0, 0, 0.35 * rootLift));
        normal = normalize(lerp(bladeN, leaf.groundNormal, rootNormBlend));
        geomN = normalize(lerp(bladeGeomN, leaf.groundNormal, rootNormBlend));
    } else {
        normal = normalize(n + float3(0, 0, 0.58));
        geomN = normalize(n + float3(0, 0, 0.35));
    }

    float shadow = coarseVisibility(leaf.world + 0.042 * l);
    float cosine = dot(n, l);
    float3 diffuse = base * (0.14 + 0.86 * saturate(dot(normal, l)));
    if (terrainEnabled(16)) {
        float forward = pow(saturate(dot(l, -v)), 5.0);
        float scatter = (0.36 * saturate(-cosine) + forward * (0.23 + 1.23 * tip))
                      * scatterGain * (1.0 - rootSoilBlend);
        diffuse += base * scatterTint * scatter;
    }
    float sunFactor = shadow * cloudSun(leaf.world);
    float3 direct = diffuse * sunlight[9].rgb * (sunFactor * cavity / pi);
    float3 skyIrr = skyIrradiance(normal) / pi;
    float3 indirect = base * skyIrr;

    // Match scene.slang's rough-dielectric directBrdf + indirectBrdf sky Fresnel specular
    // right at soil contact so grazing foreground roots match terrain luminance & sky tint seamlessly.
    if (rootSoilBlend > 0.001) {
        float nl = saturate(dot(normal, l));
        float nv = max(0.001, dot(normal, v));
        float alpha = max(0.0025, rough * rough);
        float a2 = alpha * alpha;
        float3 hVec = normalize(v + l);
        float nh = saturate(dot(normal, hVec));
        float dTerm = (1.0 - nh * nh) + nh * nh * a2;
        float D = a2 / (pi * dTerm * dTerm);
        float V = 0.5 / (nl * sqrt(a2 + (1.0 - a2) * nv * nv) + nv * sqrt(a2 + (1.0 - a2) * nl * nl));
        float xF = 1.0 - saturate(dot(v, hVec));
        float F = 0.04 + 0.96 * (xF * xF * xF * xF * xF);
        float3 soilDirect = ((1.0 - F) * base / pi + D * V * F) * nl * sunlight[9].rgb * sunFactor;
        float soilEnvF = (0.04 + (1.0 - 0.04) / 21.0) * (1.0 - 0.55 * alpha);
        float3 soilIndirect = ((1.0 - soilEnvF) * base + soilEnvF) * skyIrr;
        direct = lerp(direct, soilDirect, rootSoilBlend);
        indirect = lerp(indirect, soilIndirect, rootSoilBlend);
    }
    brushRing(leaf.world, direct, indirect);

    Output o;
    o.direct = float4(direct, 1);
    o.id = 0x20000000u | leaf.id;
    o.albedoRoughness = float4(srgb(base), rough);
    o.normals = float4(normal * 0.5 + 0.5, cavity);
    o.geometry = float4(geomN * 0.5 + 0.5, shadow);
    o.indirect = float4(indirect, 0);
    return o;
}
