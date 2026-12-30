#include "grass_instance.slang"

float4 hash24(int2 p) {
    uint2 h0 = uint2(p) * uint2(0x9e3779b9u, 0x85ebca6bu);
    h0 = (h0 ^ (h0.yx >> 16u)) * uint2(0x7feb352du, 0x846ca68bu);
    h0 ^= h0.yx >> 15u;
    uint2 h1 = (h0 ^ uint2(0x27d4eb2du, 0x165667b1u)) * uint2(0x85ebca6bu, 0x9e3779b9u);
    h1 ^= h1.yx >> 15u;
    return float4(h0.x & 65535u, h0.y & 65535u, h1.x & 65535u, h1.y & 65535u) * (1.0 / 65535.0);
}

// World-space invariant 4-channel smooth 2D value noise (one 4-corner hash fetch for 4 fields).
float4 meadowNoise4(float2 p) {
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    float2 w = f * f * (3.0 - 2.0 * f);
    float4 a = hash24(cell);
    float4 b = hash24(cell + int2(1, 0));
    float4 c = hash24(cell + int2(0, 1));
    float4 d = hash24(cell + int2(1, 1));
    return lerp(lerp(a, b, w.x), lerp(c, d, w.x), w.y);
}

float2 meadowRot(float2 p) {
    return float2(0.8 * p.x + 0.6 * p.y, -0.6 * p.x + 0.8 * p.y);
}

// Fast shadow caster position for primary shoots (leaves 0..2 only).
// Skips world-space multi-corner noise & trig across all 3 shadow cascades
// so cascade shadows stay comfortably under budget while matching silhouettes.
float3 leafShadowPoint(Blade b, uint vertex, float ringScale) {
    uint leaf = (vertex + 1) / 9;
    uint k = uint(clamp(int((vertex + 1) % 9) - 1, 0, 6));
    float t = (k / 2) / 3.0;
    float side = k == 6 ? 0 : (k % 2 == 0 ? -1 : 1);

    uint seed = b.seed + leaf * 0x9e3779b9u;
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed ^= seed >> 15;
    float4 variation = float4(seed & 255, (seed >> 8) & 255, (seed >> 16) & 255, seed >> 24) / 255.0;

    float press = saturate(b.depth / b.height);
    float3 axis = normalize(lerp(float3(0, 0, 1), b.ground, 0.58));
    float yaw = b.yaw + leaf * 2.39996 + (variation.x - 0.5) * 1.15;
    float s, c;
    sincos(yaw, s, c);
    float3 across = normalize(cross(b.ground, float3(c, s, 0)));
    float3 outwards = cross(across, b.ground);
    float3 lay = float3(b.lay, 0);
    lay.z = -dot(lay, b.ground) / max(0.1, b.ground.z);

    float slopeVigor = lerp(0.76, 1.0, smoothstep(0.78, 0.94, b.ground.z));
    float bladeH = b.height * slopeVigor * (leaf == 0 ? (0.82 + 0.32 * variation.y)
                                                      : (0.65 + 0.36 * variation.y));
    float lean = bladeH * (leaf == 0 ? (0.09 + 0.24 * variation.z) : (0.16 + 0.48 * variation.z));
    float3 bend = float3(b.bend, 0) * (leaf == 0 ? 1.0 : (bladeH / b.height));
    float3 sweep = lerp(outwards * lean + bend, lay * bladeH, press) * ringScale;
    float drop = min(0.5 * bladeH, (2.0 / 3.0) * dot(bend, bend) / max(0.05, bladeH)) * (1.0 - press) * ringScale;
    float width = (0.0041 + 0.0047 * variation.x) * (1.0 - 0.70 * t * t) * ringScale * 1.22;

    float3 base = b.anchor;
    if (leaf > 0) {
        base += outwards * (0.012 + 0.082 * variation.w) + across * ((variation.y - 0.5) * 0.084);
    }
    float buried = leaf > 0 ? 0.024 : 0.009;
    float3 stem = axis * (bladeH * (1.0 - press) * ringScale + buried);
    float3 point = base - buried * b.ground + stem * t + sweep * (t * t);
    point.z -= drop * t * t * t;
    float3 edge = normalize(across + (t - 0.5) * 0.88 * outwards);
    return point + edge * (width * side);
}

// Seven strip vertices, two at the base, two on each intermediate section, one at the tip.
// Repeat endpoints to separate strips within one instanced draw.
// botanical: x = kind (0 grass, 1 seed-ear, 2 clover/herb, 3 daisy, 4 buttercup, 5 violet),
//            y = dry tip / hue accent, z = root contact AO, w = distance/ring vigor.
float3 leafPoint(Blade b, uint vertex, float3 eye, float ringScale, out float3 normal, out float2 uv,
                 out float3 tint, out float4 botanical, out float2 rootXy,
                 float4 gpuWind = float4(0, 0, 0, 1), float windTime = 0.0) {
    uint leaf = (vertex + 1) / 9;
    uint k = uint(clamp(int((vertex + 1) % 9) - 1, 0, 6));
    float t = (k / 2) / 3.0;
    float side = k == 6 ? 0 : (k % 2 == 0 ? -1 : 1);
    uv = float2(side, t);
    rootXy = b.anchor.xy;

    uint seed = b.seed + leaf * 0x9e3779b9u;
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed ^= seed >> 15;
    float4 variation = float4(seed & 255, (seed >> 8) & 255, (seed >> 16) & 255, seed >> 24) / 255.0;

    uint rSeed = (b.seed ^ (b.seed >> 16)) * 0x846ca68bu;
    rSeed ^= rSeed >> 15;
    float4 rootVar = float4(rSeed & 255, (rSeed >> 8) & 255, (rSeed >> 16) & 255, rSeed >> 24) / 255.0;

    float2 p = b.anchor.xy;
    float2 pr = meadowRot(p);
    // One 4-channel smooth noise fetch supplies stand height, moisture, and clumping.
    float4 eco = meadowNoise4(p * 0.21 + float2(1.7, -2.3));
    float macroGrowth = eco.x;
    float moisture = eco.y;
    float clump = eco.z;

    // Only leaves 3..10 can ever carry wildflower colonies or herb-patch overrides;
    // one 4-channel noise fetch gives all 3 flower drifts plus the herb-patch field.
    float flowerKind = 0.0;
    bool hasFlower1 = false;
    bool hasFlower2 = false;
    bool herbPatch = false;
    if (leaf >= 3 && leaf <= 10) {
        float4 drifts = meadowNoise4(pr * 0.34 + float2(1.4, -2.1));
        float fineMod = 0.5 + 0.5 * sin(dot(p, float2(1.37, -1.11)) + drifts.w * 3.14);
        float flatSlope = smoothstep(0.84, 0.95, b.ground.z);
        float daisyDrift = flatSlope * smoothstep(0.54, 0.80, 0.74 * drifts.x + 0.26 * fineMod);
        float butterDrift = flatSlope * smoothstep(0.55, 0.81, 0.74 * drifts.y + 0.26 * (1.0 - fineMod));
        float violetDrift = flatSlope * smoothstep(0.56, 0.82, 0.74 * drifts.z + 0.26 * eco.w);
        float flowerStrength = 0.0;
        if (daisyDrift >= butterDrift && daisyDrift >= violetDrift) {
            flowerKind = 3.0;
            flowerStrength = daisyDrift;
        } else if (butterDrift >= violetDrift) {
            flowerKind = 4.0;
            flowerStrength = butterDrift;
        } else {
            flowerKind = 5.0;
            flowerStrength = violetDrift;
        }
        hasFlower1 = flowerStrength > 0.06 && rootVar.x < flowerStrength * 0.84;
        hasFlower2 = flowerStrength > 0.24 && rootVar.y < flowerStrength * 0.66;
        herbPatch = drifts.w > 0.56 && !hasFlower1;
    }
    bool tallStand = macroGrowth > 0.48;

    float press = saturate(b.depth / b.height);
    float3 axis = normalize(lerp(float3(0, 0, 1), b.ground, 0.58));
    bool close = leaf >= 3;
    float3 eyeVec = eye - b.anchor;
    float distance = sqrt(dot(eyeVec, eyeVec));
    float detailFade = close ? (1.0 - smoothstep(13.5, 20.0, distance)) : 1.0;
    float vigor = detailFade * ringScale;
    float gpuSpeed = length(gpuWind.xy);
    float windSpeed = max(length(b.bend), gpuSpeed * 0.025);
    // Live GPU gust sway vector (quadratic aerodynamic drag scaled by lee shelter, 0 when calm).
    float2 gpuBendXY = gpuWind.xy * min(0.24 / max(1e-4, gpuSpeed), 0.0145 * gpuSpeed);
    float gustWave = sin(windTime * 6.4 - dot(p, gpuWind.xy) * 0.55 + eco.w * 6.28318);

    // Local tangent basis for the root's clump orientation.
    float yaw = b.yaw + leaf * 2.39996 + (variation.x - 0.5) * 1.15;
    float s, c;
    sincos(yaw, s, c);
    float3 across = normalize(cross(b.ground, float3(c, s, 0)));
    float3 outwards = cross(across, b.ground);
    float3 lay = float3(b.lay, 0);
    lay.z = -dot(lay, b.ground) / max(0.1, b.ground.z);

    // Rich botanical green palette spanning deep cool shade green to sunlit warm yellow-green.
    float warmSun = saturate(0.54 * (1.0 - moisture) + 0.46 * macroGrowth + (rootVar.z - 0.5) * 0.36);
    float3 deepGreen = float3(0.020, 0.072, 0.018);
    float3 lushGreen = float3(0.054, 0.142, 0.026);
    float3 sunGreen = float3(0.158, 0.214, 0.036);
    float3 bladeTint = lerp(lerp(deepGreen, lushGreen, smoothstep(0.0, 0.54, warmSun)),
                            sunGreen, smoothstep(0.46, 1.0, warmSun));
    bladeTint *= (0.80 + 0.38 * variation.y) * (0.86 + 0.26 * clump);
    // Soften extreme dark-vs-light micro-contrast beyond 14 m so distant ridge silhouettes stay shimmer-free.
    float farSoftTint = smoothstep(14.0, 24.0, distance);
    bladeTint = lerp(bladeTint, lerp(lushGreen, sunGreen, 0.42) * (0.88 + 0.24 * variation.y), farSoftTint * 0.65);

    // --- Archetype D: 3D Wildflower Blossoms & Stems (leaves 3..6 and 7..10) ---
    bool isFlowerSlot1 = hasFlower1 && leaf >= 3 && leaf <= 6;
    bool isFlowerSlot2 = hasFlower2 && leaf >= 7 && leaf <= 10;
    if (isFlowerSlot1 || isFlowerSlot2) {
        uint sub = isFlowerSlot1 ? (leaf - 3) : (leaf - 7);
        uint fHash = (b.seed + (isFlowerSlot1 ? 0x27d4eb2du : 0x165667b1u)) * 0x7feb352du;
        fHash ^= fHash >> 15;
        float4 fv = float4(fHash & 255, (fHash >> 8) & 255, (fHash >> 16) & 255, fHash >> 24) / 255.0;

        float fYaw = b.yaw + (isFlowerSlot1 ? 0.6 : 3.7) + (fv.x - 0.5) * 1.6;
        float fs, fc;
        sincos(fYaw, fs, fc);
        float3 fAcross = normalize(cross(b.ground, float3(fc, fs, 0)));
        float3 fOut = cross(fAcross, b.ground);
        float3 fBase = b.anchor + fOut * (0.018 + 0.075 * fv.w) + fAcross * ((fv.y - 0.5) * 0.080);
        rootXy = fBase.xy;

        float stemH = b.height * (flowerKind == 3.0 ? (0.84 + 0.40 * fv.z)
                                : flowerKind == 4.0 ? (0.66 + 0.34 * fv.z)
                                                    : (0.78 + 0.40 * fv.z));
        if (isFlowerSlot2) stemH *= 0.84;
        float stemLean = stemH * (0.10 + 0.20 * fv.y);
        // Synchronized GPU gust sway & shelter-damped flutter (strictly 0 when calm).
        float flutterAmp = min(1.0, gpuSpeed * 0.45);
        float phase = windTime * 7.8 - dot(p, gpuWind.xy) * 0.65 + fv.x * 6.28318;
        float3 flutter = (fAcross * sin(phase) + fOut * (0.55 * cos(phase * 1.37 + 1.1)))
                       * (0.024 * stemH * flutterAmp * (1.0 - press));
        float2 coupledBend = gpuSpeed > 1e-4 ? lerp(b.bend, gpuBendXY, 0.45) : b.bend;
        float3 fBend = float3(coupledBend, 0) * (1.36 * stemH / b.height) + flutter;
        float3 fSweep = lerp(fOut * stemLean + fBend, lay * stemH, press) * vigor;
        float fDrop = min(0.5 * stemH, (2.0 / 3.0) * dot(fBend, fBend) / max(0.05, stemH)) * (1.0 - press) * vigor;
        float buried = 0.036;
        float3 stemVec = axis * (stemH * (1.0 - press) * vigor + buried);

        if (sub == 0) {
            // Cylindrical view-aligned flower stalk rising solidly from soil into a green calyx receptacle.
            // Facing the camera around tang prevents stems from collapsing edge-on against pale rock.
            float tStem = k <= 1 ? 0.0 : (k <= 3 ? 0.45 : (k <= 5 ? 0.94 : 1.0));
            uv = float2(side, tStem);
            float3 point = fBase - buried * b.ground + stemVec * tStem + fSweep * (tStem * tStem);
            point.z -= fDrop * tStem * tStem * tStem;
            float3 tang = normalize(stemVec + 2.0 * tStem * fSweep - float3(0, 0, 3.0 * fDrop * tStem * tStem));
            float3 toEye = eye - point;
            float3 stemSide = cross(tang, toEye);
            float sideLenSq = dot(stemSide, stemSide);
            stemSide = sideLenSq > 1e-8 ? stemSide * rsqrt(sideLenSq) : fAcross;
            float calyxFlare = (k >= 4 && k <= 5) ? 1.32 : 1.0;
            float worldStemW = (0.0044 + 0.0014 * fv.y) * (1.0 - 0.14 * tStem);
            float minScreenW = 0.00105 * min(distance, 5.5);
            float stemW = max(worldStemW, minScreenW) * calyxFlare * vigor;
            float3 viewDir = toEye * rsqrt(max(1e-8, dot(toEye, toEye)));
            normal = normalize(lerp(viewDir, float3(0, 0, 1), 0.35) + 0.42 * side * stemSide);
            tint = lerp(float3(0.030, 0.105, 0.024), float3(0.068, 0.148, 0.030), fv.z);
            botanical = float4(0.0, 0.0, 0.56, vigor);
            return point + stemSide * (stemW * side);
        }

        // Blossom head physically seated directly onto the swaying stem calyx (t = 1).
        float3 stemDir = normalize(stemVec + 2.0 * fSweep - float3(0, 0, 3.0 * fDrop));
        float3 tipPos = fBase - buried * b.ground + stemVec + fSweep - float3(0, 0, fDrop) - stemDir * 0.006;
        float3 headUp = normalize(lerp(stemDir, float3(0, 0, 1), 0.38) + fOut * ((fv.w - 0.35) * 0.26));
        float3 headRef = abs(headUp.z) < 0.96 ? float3(0, 0, 1) : float3(1, 0, 0);
        float3 headX = normalize(cross(headRef, headUp));
        float3 headY = cross(headUp, headX);

        float petalAngle = fYaw + float(sub - 1) * 1.04719755 + (fv.z - 0.5) * 0.22;
        float ps, pc;
        sincos(petalAngle, ps, pc);
        float3 along = headX * pc + headY * ps;
        float3 perp = -headX * ps + headY * pc;

        float distGrow = 1.0 + 0.38 * smoothstep(8.0, 18.0, distance);
        float blossomScale = vigor * (1.0 - 0.20 * press) * distGrow;

        if (flowerKind == 5.0) {
            // Wild Red Clover / Meadow Knapweed: 3 crossed upright 3D petal crowns fused directly at tipPos.
            float crownH = (0.017 + 0.009 * fv.y) * blossomScale;
            float crownR = (0.013 + 0.006 * fv.z) * blossomScale;
            float hFrac = k <= 1 ? -0.08 : (k <= 3 ? 0.36 : (k <= 5 ? 0.82 : 1.08));
            float wFrac = k <= 1 ? 0.24 : (k <= 3 ? 0.88 : (k <= 5 ? 1.00 : 0.0));
            float bendOut = (k <= 1 ? 0.0 : (k <= 3 ? 0.16 : (k <= 5 ? 0.24 : 0.05))) * crownR;
            float3 pos = tipPos + headUp * (hFrac * crownH)
                       + along * (side * crownR * wFrac)
                       + perp * bendOut;
            uv = float2(side, saturate(hFrac));
            normal = normalize(headUp * 0.55 + along * (side * 0.68) + perp * 0.32);
            tint = lerp(float3(0.36, 0.12, 0.48), float3(0.56, 0.20, 0.44), fv.w);
            botanical = float4(5.0, fv.x, 0.78, vigor);
            return pos;
        }

        // Daisy (kind 3) & Buttercup (kind 4): 3 crossed cupped 3D petal ribbons fused at tipPos.
        float radius = (flowerKind == 3.0 ? (0.0180 + 0.0085 * fv.y) : (0.0140 + 0.0065 * fv.y)) * blossomScale;
        float u = k <= 1 ? -0.94 : (k <= 3 ? -0.35 : (k <= 5 ? 0.35 : 0.96));
        float petalW = k <= 1 ? 0.10 : (k <= 5 ? (flowerKind == 3.0 ? 0.40 : 0.56) : 0.0);
        float cup = (flowerKind == 3.0 ? 0.18 : 0.46) * radius * (u * u + 0.30 * side * side);
        float3 pos = tipPos + along * (u * radius) + perp * (side * radius * petalW) + headUp * cup;
        uv = float2(side, u * 0.5 + 0.5);
        normal = normalize(headUp + along * (u * (flowerKind == 3.0 ? 0.22 : 0.48)) + perp * (side * 0.20));
        tint = flowerKind == 3.0
            ? lerp(float3(0.76, 0.75, 0.68), float3(0.84, 0.82, 0.75), fv.x)
            : lerp(float3(0.82, 0.52, 0.02), float3(0.90, 0.64, 0.03), fv.x);
        botanical = float4(flowerKind, fv.y, 0.86, vigor);
        return pos;
    }

    // --- Archetype C: Lush Ground-Hugging Clover & Broad Meadow Herb Carpet ---
    bool isUnderstoryHerb = (leaf >= 14 && leaf <= 18) || (herbPatch && leaf >= 3 && leaf <= 10);
    if (isUnderstoryHerb) {
        uint idx = leaf >= 14 ? (leaf - 14) : (leaf - 3);
        uint cluster = idx / 3;
        uint petalIdx = idx % 3;
        uint cHash = (b.seed + cluster * 0x517cc1b7u) * 0x7feb352du;
        cHash ^= cHash >> 15;
        float4 cv = float4(cHash & 255, (cHash >> 8) & 255, (cHash >> 16) & 255, cHash >> 24) / 255.0;
        float cYaw = b.yaw + cluster * 2.15 + petalIdx * 2.0943951 + (variation.x - 0.5) * 0.45;
        float cs, cc;
        sincos(cYaw, cs, cc);
        float3 hAcross = normalize(cross(b.ground, float3(cc, cs, 0)));
        float3 hOut = cross(hAcross, b.ground);
        float3 hBase = b.anchor + hOut * (0.012 + 0.078 * cv.w) + hAcross * ((cv.y - 0.5) * 0.092);
        rootXy = hBase.xy;

        float leafLen = b.height * (herbPatch ? (0.34 + 0.30 * variation.y) : (0.26 + 0.24 * variation.y));
        float petioleH = leafLen * (0.34 + 0.24 * cv.z);
        float2 herbBend = gpuSpeed > 1e-4 ? lerp(b.bend, gpuBendXY, 0.35) : b.bend;
        float3 hBend = float3(herbBend, 0) * (0.38 * leafLen / b.height);
        float3 hSweep = lerp(hOut * (leafLen * (0.98 + 0.36 * variation.z)) + hBend, lay * leafLen, press) * vigor;
        float buried = 0.036;
        float3 stem = axis * (petioleH * (1.0 - press) * vigor + buried);

        float shapeProfile = k <= 1 ? 0.32 : (k <= 3 ? 0.96 : (k <= 5 ? 1.0 : 0.0));
        float leafW = (0.0145 + 0.0105 * variation.x) * shapeProfile * vigor
                    * (1.0 + 0.32 * smoothstep(7.0, 18.0, distance));
        float3 point = hBase - buried * b.ground + stem * sqrt(t) + hSweep * (t * (0.58 + 0.42 * t));
        float3 tang = normalize(stem * (0.5 / max(0.15, sqrt(t))) + hSweep * (0.58 + 0.84 * t));
        normal = normalize(lerp(cross(hAcross, tang), b.ground, 0.54) + 0.20 * side * hAcross);
        tint = lerp(float3(0.020, 0.082, 0.022), float3(0.050, 0.132, 0.026), 0.55 * moisture + 0.45 * variation.z);
        tint *= 0.84 + 0.30 * cv.y;
        botanical = float4(2.0, cv.x, 0.50, vigor);
        return point + hAcross * (leafW * side);
    }

    // --- Archetype B: Tall Meadow Grass Stalks with Slender Golden-Olive Seed Heads (Ähren) ---
    bool isSeedEar = tallStand && (leaf >= 3 && leaf <= 5) && rootVar.w < 0.72;
    if (isSeedEar) {
        float growth = lerp(0.88, 1.18, macroGrowth) * lerp(0.90, 1.12, clump);
        float stalkH = b.height * growth * (1.20 + 0.50 * variation.y);
        float stalkLean = stalkH * (0.14 + 0.26 * variation.z);
        float flutterAmp = min(1.0, gpuSpeed * 0.42);
        float phase = windTime * 6.9 - dot(p, gpuWind.xy) * 0.58 + variation.w * 6.28318;
        float3 flutter = across * (0.022 * stalkH * sin(phase) * flutterAmp * (1.0 - press));
        float2 earBend = gpuSpeed > 1e-4 ? lerp(b.bend, gpuBendXY, 0.45) : b.bend;
        float3 sBend = float3(earBend, 0) * (1.28 * stalkH / b.height) + flutter;
        float3 sSweep = lerp(outwards * stalkLean + sBend, lay * stalkH, press) * vigor;
        float earNod = 0.060 * stalkH * (1.0 - press) * vigor;
        float drop = min(0.5 * stalkH, (2.0 / 3.0) * dot(sBend, sBend) / max(0.05, stalkH)) * (1.0 - press) * vigor;

        float tEar = k <= 1 ? 0.0 : (k <= 3 ? 0.56 : (k <= 5 ? 0.78 : 1.0));
        uv = float2(side, tEar);
        float earProfile = k <= 1 ? 0.48 : (k <= 3 ? 0.40 : (k <= 5 ? 1.66 : 0.0));
        float stalkW = (0.0034 + 0.0018 * variation.x) * earProfile * vigor;

        float3 base = b.anchor + outwards * (0.010 + 0.075 * variation.w) + across * ((variation.y - 0.5) * 0.075);
        rootXy = base.xy;
        float buried = 0.036;
        float3 stem = axis * (stalkH * (1.0 - press) * vigor + buried);
        float3 point = base - buried * b.ground + stem * tEar + sSweep * (tEar * tEar);
        point.z -= (drop + earNod) * tEar * tEar * tEar;
        float3 tang = normalize(stem + 2.0 * tEar * sSweep - float3(0, 0, 3.0 * (drop + earNod) * tEar * tEar));
        float3 edge = normalize(across + (tEar - 0.5) * 0.55 * outwards);
        normal = normalize(cross(edge, tang) + 0.34 * side * edge);
        tint = bladeTint;
        botanical = float4(1.0, variation.z, 0.44, vigor);
        return point + edge * (stalkW * side);
    }

    // --- Archetype A & Primary Meadow Grass Blades (including leaf 0 exact metric bend) ---
    float slopeVigor = lerp(0.74, 1.0, smoothstep(0.78, 0.94, b.ground.z));
    float patchGrowth = lerp(0.74, 1.14, macroGrowth) * lerp(0.86, 1.10, clump) * slopeVigor;
    float bladeH;
    if (leaf == 0) {
        bladeH = b.height * clamp(patchGrowth, 0.72, 1.06) * (0.87 + 0.35 * variation.y);
    } else if (!close) {
        bladeH = b.height * clamp(patchGrowth, 0.70, 1.06) * (0.69 + 0.40 * variation.y);
    } else if (leaf >= 19) {
        bladeH = b.height * (0.34 + 0.36 * variation.y);
    } else {
        bladeH = b.height * patchGrowth * (0.44 + 0.70 * variation.y);
    }

    float lean = bladeH * (leaf == 0 ? (0.09 + 0.24 * variation.z)
                                     : (leaf >= 19 ? (0.50 + 0.48 * variation.z)
                                                   : (close ? (0.20 + 0.52 * variation.z)
                                                            : (0.16 + 0.48 * variation.z))));
    float3 curl = outwards * lean;
    float3 bend = float3(b.bend, 0) * (leaf == 0 ? 1.0 : (bladeH / b.height));
    if (leaf > 0 && gpuSpeed > 1e-4) {
        // Couple secondary tillers directly to the 3D GPU wind volume (gust waves & lee shelter).
        float2 eddy = gpuBendXY * (0.35 + 0.14 * gustWave * (0.6 + 0.4 * variation.x));
        bend.xy = lerp(bend.xy, eddy * (bladeH / b.height), 0.38);
    }
    float3 sweep = lerp(curl + bend, lay * bladeH, press) * vigor;
    float drop = min(0.5 * bladeH, (2.0 / 3.0) * dot(bend, bend) / max(0.05, bladeH)) * (1.0 - press) * vigor;

    // Dedicated finely-resolved lower root-emergence segment on close tussock blades (0 -> 0.24 -> 0.62 -> 1.0).
    float tBlade = close ? (k <= 1 ? 0.0 : (k <= 3 ? 0.24 : (k <= 5 ? 0.62 : 1.0))) : t;
    uv = float2(side, tBlade);

    // Subtle root base width taper prevents wide rectangular bottom cuts at soil contact.
    float baseTaper = (k <= 1 && distance < 9.0) ? lerp(0.56, 1.0, smoothstep(4.5, 9.0, distance)) : 1.0;
    float width = (close ? (0.0044 + 0.0048 * variation.x) : (0.0041 + 0.0047 * variation.x))
                * baseTaper * (1.0 - 0.70 * tBlade * tBlade) * vigor;
    width *= close ? (leaf >= 19 ? 1.24 : 1.04) : (1.22 + 0.76 * smoothstep(7.0, 22.0, distance));

    float3 base = b.anchor;
    if (leaf > 0) {
        float spread = close ? lerp(0.105, 0.078, clump) : 0.082;
        base += outwards * (0.012 + spread * variation.w)
              + across * ((variation.y - 0.5) * (close ? spread * 1.12 : 0.084));
    }
    rootXy = base.xy;
    // Sink tiller roots deeper so blades stay firmly planted across convex hilltops.
    float buried = leaf > 0 ? (close ? 0.042 : 0.036) : 0.012;
    float3 stem = axis * (bladeH * (1.0 - press) * vigor + buried);
    float3 point = base - buried * b.ground + stem * tBlade + sweep * (tBlade * tBlade);
    point.z -= drop * tBlade * tBlade * tBlade;
    float3 tang = normalize(stem + 2.0 * tBlade * sweep - float3(0, 0, 3.0 * drop * tBlade * tBlade));
    float3 edge = normalize(across + (tBlade - 0.5) * 0.88 * outwards);
    normal = normalize(cross(edge, tang) + 0.30 * side * edge);

    float dryTip = smoothstep(0.56, 0.94, variation.z * 0.65 + (1.0 - moisture) * 0.45)
                 * smoothstep(0.22, 0.38, bladeH);
    float rootAo = leaf >= 19 ? lerp(0.68, 0.78, variation.w) : lerp(0.60, 0.72, variation.w);
    tint = bladeTint;
    botanical = float4(0.0, dryTip, rootAo, vigor);
    return point + edge * (width * side);
}
