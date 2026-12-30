#pragma once
#include "ground_root.slang"

// Soft physical relief-map competition (no hard stamp edges, exact 0/1 at bounds).
// Raised pebbles, gravel stones, and rock ledges poke organically through soil/moss.
float reliefMix(float rA, float rB, float mask, float contrast) {
    float m = saturate(mask);
    float edge = smoothstep(0.0, 0.06, m) * (1.0 - smoothstep(0.94, 1.0, m));
    float a = rA * (1.0 - m) + (1.0 - m);
    float b = rB * m + m;
    float hBlend = saturate(0.5 + 0.5 * (b - a) / max(0.04, contrast));
    return lerp(m, hBlend, edge);
}

// Triplanar axis weights honoring the --no-triplanar diagnostic toggle and pruning
// negligible axes on flat meadows and shallow lakebeds for fast opaque shading.
float3 groundTriplanarWeights(float3 n) {
    if (!terrainEnabled(2)) {
        return float3(0.0, 0.0, 1.0);
    }
    float3 w = pow(abs(n), 5.0);
    w *= smoothstep(0.025, 0.085, w);
    return w / max(1e-6, w.x + w.y + w.z);
}

// Compile-time specialized descriptor fetches (zero runtime slot branches, zero waterfall loops).
// Slot: 0=ganges_river_pebbles(6), 1=mossy_rock(7), 2=forest_floor(8), 3=stony_dirt_path(groundColor).
void fetchLayerMaps<let Slot : int, let NeedMacro : bool>(
    float2 uv, float level, bool needDisp,
    out float4 col, out float4 nrm, out float dispVal, out float macroVal) {
    float macroLevel = min(12.0, level + 3.0);
    float2 mUv = groundMacroUv(uv);
    float4 mCol = float4(0.14, 0.14, 0.14, 1.0);
    if (Slot == 0) {
        col = riverColor[6].SampleLevel(linearSampler, uv, level);
        nrm = riverNormal[6].SampleLevel(linearSampler, uv, level);
        dispVal = needDisp ? groundDisp[0].SampleLevel(linearSampler, uv, level) : nrm.a;
        if (NeedMacro) mCol = riverColor[6].SampleLevel(linearSampler, mUv, macroLevel);
    } else if (Slot == 1) {
        col = riverColor[7].SampleLevel(linearSampler, uv, level);
        nrm = riverNormal[7].SampleLevel(linearSampler, uv, level);
        dispVal = needDisp ? groundDisp[1].SampleLevel(linearSampler, uv, level) : nrm.a;
        if (NeedMacro) mCol = riverColor[7].SampleLevel(linearSampler, mUv, macroLevel);
    } else if (Slot == 2) {
        col = riverColor[8].SampleLevel(linearSampler, uv, level);
        nrm = riverNormal[8].SampleLevel(linearSampler, uv, level);
        dispVal = needDisp ? groundDisp[2].SampleLevel(linearSampler, uv, level) : nrm.a;
        if (NeedMacro) mCol = riverColor[8].SampleLevel(linearSampler, mUv, macroLevel);
    } else {
        col = groundColor.SampleLevel(linearSampler, uv, level);
        nrm = groundNormal.SampleLevel(linearSampler, uv, level);
        float stoneLuma = dot(col.rgb, float3(0.30, 0.58, 0.12));
        dispVal = saturate(0.56 * nrm.a + 0.44 * saturate(stoneLuma * 2.7));
        if (NeedMacro) mCol = groundColor.SampleLevel(linearSampler, mUv, macroLevel);
    }
    macroVal = dot(mCol.rgb, float3(0.299, 0.587, 0.114));
}

// Single-axis fast fetch for mirror reflections and deeply submerged lakebeds.
Material sampleDominantAxis<let Slot : int>(
    float3 p, float3 n, float3 dpx, float3 dpy, float3 w, float tileM, float mipBias,
    out float relief) {
    float3 s = select(n < 0, float3(-1), float3(1));
    float3 tVec, bVec;
    if (!terrainEnabled(2) || (w.z >= w.x && w.z >= w.y)) {
        tVec = float3(s.z, 0, 0); bVec = float3(0, 1, 0);
    } else if (w.x >= w.y) {
        tVec = float3(0, s.x, 0); bVec = float3(0, 0, 1);
    } else {
        tVec = float3(0, 0, s.y); bVec = float3(1, 0, 0);
    }
    float invTile = 1.0 / tileM;
    float2 uv = float2(dot(p, tVec), -dot(p, bVec)) * invTile;
    float2 dx = float2(dot(dpx, tVec), -dot(dpx, bVec)) * invTile;
    float2 dy = float2(dot(dpy, tVec), -dot(dpy, bVec)) * invTile;
    float level = max(0.0, 12.0 + mipBias + 0.5 * log2(max(1e-12, max(dot(dx, dx), dot(dy, dy)))));
    float4 col, nrm;
    float dispVal, macroVal;
    fetchLayerMaps<Slot, false>(uv, level, false, col, nrm, dispVal, macroVal);
    float3 map = nrm.xyz * 2.0 - 1.0;
    float3 gradient = (map.x * tVec + map.y * bVec) / max(0.08, map.z);
    relief = dispVal;
    float3 detailN = normalize(n + gradient - n * dot(n, gradient));
    Material mat = { col.rgb, col.a, 0.0, enabled(8) ? detailN : n, nrm.a };
    return mat;
}

// Samples one verified 4K PBR+relief ground layer via triplanar projection with
// smooth domain warp + rotated macro octave anti-tiling. Uses [loop] to keep
// VGPR register pressure low and GPU warp occupancy high.
Material sampleOrganicLayer<let Slot : int>(
    float3 p, float3 n, float3 dpx, float3 dpy, float3 w,
    float tileM, bool needDisp, float mipBias,
    out float relief, out float macroMod) {
    float3 s = select(n < 0, float3(-1), float3(1));
    float invTile = 1.0 / tileM;

    float4 base = 0;
    float ao = 0;
    float3 gradient = 0;
    relief = 0;
    float macroLum = 0;

    [loop] for (int i = 0; i < 3; ++i) {
        float wi = i == 0 ? w.x : (i == 1 ? w.y : w.z);
        if (wi > 0.0) {
            float3 tVec = i == 0 ? float3(0, s.x, 0) : (i == 1 ? float3(0, 0, s.y) : float3(s.z, 0, 0));
            float3 bVec = i == 0 ? float3(0, 0, 1)   : (i == 1 ? float3(1, 0, 0)   : float3(0, 1, 0));
            float2 planeP = float2(dot(p, tVec), -dot(p, bVec));
            float2 uv = (planeP + groundMacroWarp(planeP)) * invTile;
            float2 dx = float2(dot(dpx, tVec), -dot(dpx, bVec)) * invTile;
            float2 dy = float2(dot(dpy, tVec), -dot(dpy, bVec)) * invTile;
            float level = max(0.0, 12.0 + mipBias + 0.5 * log2(max(1e-12, max(dot(dx, dx), dot(dy, dy)))));
            float4 col, nrm;
            float dispSample, mLum;
            fetchLayerMaps<Slot, true>(uv, level, needDisp, col, nrm, dispSample, mLum);
            float3 map = nrm.xyz * 2.0 - 1.0;
            gradient += wi * (map.x * tVec + map.y * bVec) / max(0.08, map.z);
            base += wi * col;
            ao += wi * nrm.a;
            relief += wi * dispSample;
            macroLum += wi * mLum;
        }
    }
    macroMod = lerp(0.82, 1.20, saturate(macroLum * 3.4));
    float3 detailN = normalize(n + gradient - n * dot(n, gradient));
    Material mat = { base.rgb, base.a, 0.0, enabled(8) ? detailN : n, ao };
    return mat;
}

void blendMaterial(inout Material dst, Material src, float t) {
    dst.base   = lerp(dst.base,   src.base,   t);
    dst.rough  = lerp(dst.rough,  src.rough,  t);
    dst.normal = normalize(lerp(dst.normal, src.normal, t));
    dst.ao     = lerp(dst.ao,     src.ao,     t);
}

// Harmonizes steep mossy_rock basin/hill faces with scanned 4K boulders so steep
// banks in 4K-Felsental and hillsides blend seamlessly without pale flat patches.
void harmonizeRockLayer(inout Material face, float relief, float3 p, float3 n, float macroMod,
                        bool valleyMode = false) {
    float band = 0.5 + 0.5 * sin(p.z * 2.3 + sin(p.x * 0.42 + p.y * 0.34) * 1.9);
    float crevice = valleyMode ? (0.48 + 0.58 * relief) : (0.56 + 0.62 * relief);
    float3 rockTint = valleyMode
        ? lerp(float3(0.76, 0.58, 0.44), float3(1.04, 0.80, 0.58), band)
        : lerp(float3(0.92, 0.90, 0.85), float3(1.26, 1.22, 1.14), band);
    // Subtle moss accumulation on upward-sloping rock ledges.
    float mossLedge = smoothstep(0.54, 0.88, n.z) * smoothstep(0.36, 0.78, relief);
    face.base *= rockTint * crevice * macroMod;
    face.base = lerp(face.base, face.base * float3(0.56, 0.86, 0.44), mossLedge * (valleyMode ? 0.18 : 0.36));
    face.rough = valleyMode ? clamp(face.rough * (1.05 - 0.14 * relief), 0.52, 0.96)
                            : clamp(face.rough * (0.94 - 0.16 * relief), 0.56, 0.92);
    if (valleyMode && enabled(8)) {
        // Accentuate rock normal relief slightly on steep basin walls to match 4K boulder micro-detail.
        face.normal = normalize(lerp(n, face.normal, 1.24));
    }
}

// Lightweight mirror/reflection ground shader (1 L1-cached albedo fetch, zero register bloat).
Material reflectionGroundMaterial(float3 p, float3 n, float3 dpx, float3 dpy,
                                  float wetnessOrDepth, bool valleyMode, bool isPath,
                                  out float wet, out float rock) {
    float3 w = groundTriplanarWeights(n);
    wet = terrainEnabled(4) ? smoothstep(0.0, 1.0, wetnessOrDepth) : 0.0;
    float slope = 1.0 - abs(n.z);
    rock = smoothstep(0.105, 0.235, slope);

    float3 s = select(n < 0, float3(-1), float3(1));
    float3 tVec, bVec;
    if (!terrainEnabled(2) || (w.z >= w.x && w.z >= w.y)) {
        tVec = float3(s.z, 0, 0); bVec = float3(0, 1, 0);
    } else if (w.x >= w.y) {
        tVec = float3(0, s.x, 0); bVec = float3(0, 0, 1);
    } else {
        tVec = float3(0, 0, s.y); bVec = float3(1, 0, 0);
    }
    float invTile = isPath ? (1.0 / 2.05) : (rock >= 0.5 ? (1.0 / 3.35)
                           : (wetnessOrDepth >= 0.55 ? (1.0 / 1.48) : (1.0 / 2.65)));
    float2 uv = float2(dot(p, tVec), -dot(p, bVec)) * invTile;
    float2 dx = float2(dot(dpx, tVec), -dot(dpx, bVec)) * invTile;
    float2 dy = float2(dot(dpy, tVec), -dot(dpy, bVec)) * invTile;
    float minMip = wetnessOrDepth > 1.0 ? 4.5 : 3.0;
    float level = max(minMip, 12.0 + 1.5 + 0.5 * log2(max(1e-12, max(dot(dx, dx), dot(dy, dy)))));

    float4 col;
    float3 tint;
    [branch] if (isPath) {
        col = groundColor.SampleLevel(linearSampler, uv, level);
        tint = float3(1.16, 1.10, 0.98);
    } else if (rock >= 0.5) {
        col = riverColor[7].SampleLevel(linearSampler, uv, level);
        tint = valleyMode ? float3(0.70, 0.54, 0.40) : float3(0.96, 0.93, 0.87);
    } else if (wetnessOrDepth >= 0.55) {
        col = riverColor[6].SampleLevel(linearSampler, uv, level);
        tint = valleyMode ? float3(0.86, 0.77, 0.64) : float3(0.82, 0.80, 0.74);
    } else {
        col = riverColor[8].SampleLevel(linearSampler, uv, level);
        tint = valleyMode ? float3(0.62, 0.62, 0.42) : float3(0.42, 0.64, 0.24);
    }

    float bed = smoothstep(1.0, 1.52, wetnessOrDepth);
    Material mat = { col.rgb * tint, col.a, 0.0, n, 1.0 };
    if (wet > 0.001) {
        float localWet = saturate(pow(wet, 0.84));
        mat.base *= lerp(1.0, 0.38, localWet);
        mat.rough = lerp(mat.rough, min(mat.rough, 0.22), localWet);
    }
    // Below the connected waterline, submerged gravel has no air-water specular film.
    mat.rough = lerp(mat.rough, 0.80, bed);
    return mat;
}

// Unified organic 4K relief-blended ground material for valley, showcase, meadow, and terrain.
Material organicGroundMaterial(
    float3 p, float3 n, float3 dpx, float3 dpy, float wetnessOrDepth, bool valleyMode,
    out float wet, out float rock, out float outRelief, bool forceDisp = false) {
    float3 w = groundTriplanarWeights(n);
    wet = terrainEnabled(4) ? smoothstep(0.0, 1.0, wetnessOrDepth) : 0.0;
    float slope = 1.0 - abs(n.z);
    rock = smoothstep(0.105, 0.235, slope);

    float bed = smoothstep(1.0, 1.52, wetnessOrDepth);
    float subMip = lerp(0.0, 0.85, bed);
    float shoreMask = smoothstep(0.16, 0.88, wetnessOrDepth);
    // In rocky valleys (4K-Felsental), scatter natural pebble scree pockets into the dry humus floor.
    float valleyScree = valleyMode
        ? smoothstep(0.36, 0.78, 0.5 + 0.5 * sin(p.x * 0.31 - p.y * 0.23 + sin(p.y * 0.17) * 1.6)) * 0.52
        : 0.0;
    float pebbleMask = max(shoreMask, valleyScree);
    bool blendingLayers = forceDisp || wet > 0.001 || (rock > 0.001 && rock < 0.999) ||
                          (pebbleMask > 0.001 && pebbleMask < 0.999);

    Material mat = (Material)0;
    float rCombined = 0.5;

    if (rock < 0.999) {
        if (pebbleMask >= 0.999) {
            float rPebble, mPebble;
            mat = sampleOrganicLayer<0>(p, n, dpx, dpy, w, 1.48, blendingLayers, subMip, rPebble, mPebble);
            float3 pebbleTone = valleyMode ? float3(0.94, 0.84, 0.70) : float3(0.88, 0.86, 0.80);
            mat.base *= pebbleTone * mPebble * lerp(0.76, 1.08, rPebble);
            rCombined = rPebble;
        } else {
            float rMeadow, mMeadow;
            mat = sampleOrganicLayer<2>(p, n, dpx, dpy, w, 2.65, true, 0.0, rMeadow, mMeadow);
            mat.base = harmonizeMeadowAlbedo(mat.base, rMeadow, mMeadow, p, valleyMode);
            mat.rough = clamp(lerp(0.84, 0.95, 1.0 - 0.35 * rMeadow), 0.76, 0.97);
            rCombined = rMeadow;

            if (pebbleMask > 0.001) {
                float rPebble, mPebble;
                Material bedLayer = sampleOrganicLayer<0>(p, n, dpx, dpy, w, 1.48, true, subMip, rPebble, mPebble);
                float3 pebbleTone = valleyMode ? float3(0.94, 0.84, 0.70) : float3(0.88, 0.86, 0.80);
                bedLayer.base *= pebbleTone * mPebble * lerp(0.76, 1.08, rPebble);
                float wShore = reliefMix(rCombined, rPebble, pebbleMask, 0.24);
                blendMaterial(mat, bedLayer, wShore);
                rCombined = lerp(rCombined, rPebble, wShore);
            }
        }
    }

    if (rock > 0.001) {
        float rRock, mRock;
        Material face = sampleOrganicLayer<1>(p, n, dpx, dpy, w, 3.35, blendingLayers || !valleyMode,
                                              subMip, rRock, mRock);
        harmonizeRockLayer(face, rRock, p, n, mRock, valleyMode);
        if (rock >= 0.999) {
            mat = face;
            rCombined = rRock;
        } else {
            float wRock = reliefMix(rCombined, rRock, rock, 0.26);
            blendMaterial(mat, face, wRock);
            rCombined = lerp(rCombined, rRock, wRock);
        }
    }

    // Crevice-wicked shoreline wetness: darkens pores first and drops roughness smoothly
    // above water, then restores matte submerged gravel roughness below the waterline.
    if (wet > 0.001) {
        float localWet = saturate(pow(wet, 0.84) * (1.16 - 0.24 * rCombined));
        mat.base *= lerp(1.0, 0.36, localWet);
        mat.rough = lerp(mat.rough, min(mat.rough, 0.20 + 0.09 * rCombined), localWet);
    }
    if (bed > 0.001) {
        mat.rough = lerp(mat.rough, 0.76 + 0.16 * rCombined, bed);
    }

    if (!enabled(8)) {
        mat.normal = n;
    }
    outRelief = rCombined;
    return mat;
}

// Overlays organic 4K relief-blended gravel/dirt footpath onto an already evaluated
// organicGroundMaterial (zero duplicate ground shader inlining).
void applyOrganicPath(
    inout Material groundMat, float rGround, float3 p, float3 n, float3 dpx, float3 dpy,
    float2 pathUv, float wet) {
    float edgeCoord = abs(pathUv.x);
    float wobble = 0.13 * sin(pathUv.y * 1.35 + p.x * 0.42)
                 + 0.07 * cos(pathUv.y * 3.15 - p.y * 0.65);
    float edgeMask = 1.0 - smoothstep(0.32 + wobble, 0.95, edgeCoord);
    if (edgeMask <= 0.0005) {
        return;
    }

    float3 w = groundTriplanarWeights(n);
    float rDirt, mDirt;
    Material pathMat = sampleOrganicLayer<3>(p, n, dpx, dpy, w, 2.05, true, 0.0, rDirt, mDirt);
    pathMat.base *= mDirt * float3(1.24, 1.18, 1.04);

    // Organic patchy river-gravel clusters scattered naturally across the path via world-space drift.
    float rGrav, mGrav;
    Material gravelMat = sampleOrganicLayer<0>(p, n, dpx, dpy, w, 1.35, true, 0.0, rGrav, mGrav);
    gravelMat.base *= mGrav * float3(0.84, 0.78, 0.68) * lerp(0.82, 1.08, rGrav);
    float patch = 0.5 + 0.5 * sin(p.x * 0.92 + p.y * 0.71 + sin(p.y * 1.8 - p.x * 1.1));
    float gravMask = saturate(0.26 + 0.42 * patch - 0.16 * edgeCoord);
    float wGrav = reliefMix(rDirt, rGrav, gravMask, 0.28);
    blendMaterial(pathMat, gravelMat, wGrav);
    float rPath = lerp(rDirt, rGrav, wGrav);

    // Gentle, natural wear brightening in the middle and earthy moss dusting near the verges.
    float verge = smoothstep(0.45, 0.92, edgeCoord);
    pathMat.base = lerp(pathMat.base, pathMat.base * float3(0.84, 0.90, 0.72), verge * 0.35);
    pathMat.rough = clamp(lerp(0.82, 0.94, 1.0 - 0.38 * rPath), 0.72, 0.96);

    if (wet > 0.001) {
        float localWet = saturate(pow(wet, 0.84) * (1.14 - 0.24 * rPath));
        pathMat.base *= lerp(1.0, 0.38, localWet);
        pathMat.rough = lerp(pathMat.rough, min(pathMat.rough, 0.22 + 0.08 * rPath), localWet);
    }

    float wPath = reliefMix(rGround, rPath, edgeMask, 0.30);
    blendMaterial(groundMat, pathMat, wPath);
    if (!enabled(8)) {
        groundMat.normal = n;
    }
}
