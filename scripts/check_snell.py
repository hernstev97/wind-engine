#!/usr/bin/env python3
"""Measure the refracted cone, stone reflection and eye path from synchronized Vulkan planes."""
import argparse
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from check_rapids import plane, read, rgb
from editor_window import check, safe_gpu

ETA = 1.333
CRITICAL = math.degrees(math.asin(1/ETA))
SIGMA = np.array([.93, .442, .316])  # inverse metres
H, W = 1080, 1920


def rays(pose):
    # Reconstruct the camera basis independently of the shader and its projection constants.
    forward = np.subtract(pose["target_m"], pose["eye_m"])
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    scale = math.tan(math.radians(pose["vertical_fov_deg"])/2)/H
    x = (2*np.arange(W)+1-W)*scale
    y = (H-1-2*np.arange(H))*scale
    raw = forward + x[None, :, None]*right + y[:, None, None]*np.cross(right, forward)
    length = np.linalg.norm(raw, axis=2)
    return raw/length[:, :, None], length


def hdr(folder, view):
    data = np.fromfile(folder/f"view-{view}/hdr.rgba16f.bin", "<f2").reshape(H, W, 4)
    check(np.isfinite(data).all(), "Nonfinite radiance")
    return data[:, :, :3].astype(float)


def attenuation(wet, clear, view, valid):
    # The reflected branch is disabled in both captures. A constant asymptotic
    # scatter colour is the only free parameter per channel. Fit on alternate
    # rows and evaluate on unseen rows, also testing zero and two traversals.
    depth = plane(wet, "depth", "f32", view)
    check(np.array_equal(depth, plane(clear, "depth", "f32", view)) and
          np.array_equal(plane(wet, view=view), plane(clear, view=view)), "Depth or ID mismatch")
    _, scale = rays(read(wet)["views"][view]["camera_pose"])
    distance = (depth*scale)[valid, None]
    lit = hdr(clear, view)[valid]
    seen = hdr(wet, view)[valid]
    train = (np.nonzero(valid)[0] % 2 == 0)
    check(len(lit) > 50000 and distance.min() > 0 and np.ptp(distance) > .2, "Insufficient path range")

    def fit(count):
        trans = np.exp(-SIGMA*distance*count)
        scatter = np.median(((seen-lit*trans)/(1-trans))[train], axis=0)
        error = seen - lit*trans - scatter*(1-trans)
        return scatter, np.sqrt(np.mean(error[~train]**2, axis=0))

    color, once = fit(1)
    _, twice = fit(2)
    zero = np.sqrt(np.mean((lit[~train]-seen[~train])**2, axis=0))
    check((color > 0).all() and (once < .001).all() and (once*10 < np.minimum(zero, twice)).all(),
          f"Beer-Lambert mismatch: zero {zero}, once {once}, twice {twice}, scatter {color}")
    return dict(pixels=len(lit), range_m=[distance.min(), distance.max()], scatter=color.tolist(),
                rmse_once=once.tolist(), rmse_twice=twice.tolist(), rmse_zero=zero.tolist())


def shoreline(flat, bare):
    # In these two views the submerged stone may change the mirror, but
    # cannot occlude *any* transmitted air ray shared by the two captures.
    counts = []
    for view in (0, 1):
        wet = (plane(flat, view=view) == 2) & (plane(bare, view=view) == 2)
        raw = plane(flat, "water-optics", view=view)
        control = plane(bare, "water-optics", view=view)
        air = wet & ((raw & (1 << 27)) != 0)
        changed = wet & (((raw ^ control) & ((1 << 25) | (1 << 27))) != 0)
        check(air.sum() > 100000 and not changed.any(),
              f"View {view}: submerged model changed {changed.sum()} air paths")
        counts.append(int(air.sum()))
    # In the upward shot every solid silhouette joins the rim. Flood from
    # outside the disc to find pieces that float in clear sky.
    sky = (plane(flat, view=1) == 2) & ((raw & (1 << 27)) != 0) & ((raw & (1 << 25)) == 0)
    land = Image.fromarray(np.pad((~sky).astype(np.uint8), 1, constant_values=1)).copy()
    ImageDraw.floodfill(land, (0, 0), 2)
    islands = int((np.asarray(land) == 1).sum())
    check(islands == 0, f"Detached bank fragments: {islands} pixels")
    return dict(invariant_air_pixels=counts, detached_land_pixels=islands)


def measure(flat, wave, bare, sky, clear):
    reports = [read(folder) for folder in (flat, wave, bare, sky, clear)]
    for data in reports:
        safe_gpu(data)
        check(data["water_probe"] and data["samples"] == 1 and not data["auto_exposure"] and
              data["refraction"] and data["sky"] and data["tick"] == 0 and
              all(v["underwater"] and abs(v["water_level_m"]+.96) < 1e-5 for v in data["views"]) and
              data["hashes"]["binary"] == reports[0]["hashes"]["binary"] and
              [v["camera_pose"] for v in data["views"]] == [v["camera_pose"] for v in reports[0]["views"]],
              "Mismatched or inactive capture")
    check([d["wind"] for d in reports] == [False, True, False, False, False] and
          [d["absorption"] for d in reports] == [True]*4+[False] and
          [d["reflections"] for d in reports] == [True]*3+[False]*2 and
          [d["world_hash"] == reports[0]["world_hash"] for d in reports] == [True, True, False, True, True]
          and "submerged" not in reports[2]["object_ids"], "Missing negative control")
    ray, _ = rays(reports[0]["camera_pose"])
    angle = np.degrees(np.arccos(ray[:, :, 2]))
    water = plane(flat) == 2
    raw = plane(flat, "water-optics")
    air = (raw & (1 << 27)) != 0
    hit = (raw & (1 << 25)) != 0
    mirror = raw >> 31 != 0
    f = (raw >> 8) & 255
    check(water.sum() > 1000000 and ((raw[water] & (1 << 26)) != 0).all() and
          (rgb(flat, "normal")[water, 2] == 0).all(), "Missing flat underside")
    bracket = [angle[water & air].max(), angle[water & ~air].min()]
    check(max(abs(value-CRITICAL) for value in bracket) <= .5 and
          air[water & (angle <= 47)].all() and not air[water & (angle >= 50)].any() and
          (f[water & ~air] == 255).all() and not hit[water & ~air].any(), f"Wrong TIR: {bracket}")
    theta = np.radians(angle[water & air & (angle < 48.5)])
    phi = np.arcsin(ETA*np.sin(theta))
    expected = .5*((np.sin(theta-phi)/np.sin(theta+phi))**2 +
                   (np.tan(theta-phi)/np.tan(theta+phi))**2)
    error = abs(expected*255-f[water & air & (angle < 48.5)])
    check(error.max() < 1, f"Fresnel error in UNORM8 units: {error.max()}")
    rgb_flat = rgb(flat).astype(np.int16)
    sky47 = water & air & ~hit & (angle >= 46.9) & (angle <= 47)
    sun = (hdr(flat, 1).max(axis=2) > 1000)
    check(sky47.sum() > 100 and rgb_flat[sky47].max(axis=1).min() > 12 and
          (water & air & hit).sum() > 10000 and sun.sum() > 10, "Missing sky, shore or solar disc")
    # The loupe samples a clear patch near 47 degrees. A single mixed
    # coverage sample on a bank silhouette is ambiguous at probe resolution.
    sky_patch = water & air & ~hit
    check(sky47[291, 1442] and sky_patch[286:297, 1437:1448].all(),
          "Missing continuous 47-degree sky in the loupe")
    check(sky_patch[150:161, 1520:1531].all(), "Foreground spike in the sky")
    shore = shoreline(flat, bare)
    # Require the stone to disappear both without the model and without
    # the mirror pass. Screen-visible primary geometry cannot count as TIR.
    tir = water & ~air & mirror & (angle >= 50) & (angle <= 60) & (plane(bare) == 2)
    rock = tir & (abs(rgb_flat-rgb(bare)).max(axis=2) > 10) & (abs(rgb_flat-rgb(sky)).max(axis=2) > 10)
    check(rock.sum() > 2000, f"Missing reflected stone: {rock.sum()}")
    both = water & (plane(wave) == 2)
    normal = 127.5-rgb(wave, "normal").astype(float)
    normal /= np.linalg.norm(normal, axis=2)[:, :, None]
    local = np.degrees(np.arccos(np.clip((ray*normal).sum(axis=2), -1, 1)))
    moving = (plane(wave, "water-optics") & (1 << 27)) != 0
    changed = both & (moving != air)
    reliable = both & (abs(local-CRITICAL) > .5)
    span = [angle[changed & ~moving].min(), angle[changed & moving].max()]
    check(not (moving[reliable] != (local[reliable] < CRITICAL)).any() and changed.sum() > 10000
          and span[0] < CRITICAL-1 and span[1] > CRITICAL+1, f"Window ignores wave slope: {span}")
    surface = attenuation(sky, clear, 0, water & air & ~hit & (angle <= 47))
    stone = attenuation(sky, clear, 2, plane(sky, view=2) == reports[0]["object_ids"]["submerged"])
    check(np.allclose(surface["scatter"], stone["scatter"], atol=.001), "Inconsistent path scatter")
    return dict(binary=reports[0]["hashes"]["binary"], critical_deg=CRITICAL, bracket_deg=bracket,
                max_fresnel_error_unorm8=error.max(), sky_at_47=int(sky47.sum()), sun_pixels=int(sun.sum()),
                refracted_solid=int((water & hit & air).sum()), shoreline=shore,
                transmission_pixels_ge_50=int((water & air & (angle >= 50)).sum()),
                tir_stone_pixels=int(rock.sum()), changed_window_pixels=int(changed.sum()),
                wave_span_deg=span, wave_classified=int(reliable.sum()), surface=surface, stone=stone)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("flat", "wave", "bare", "sky", "clear"):
        parser.add_argument(name, type=Path)
    try:
        print(json.dumps(measure(**vars(parser.parse_args())), indent=2, allow_nan=False))
    except (OSError, KeyError, ValueError, RuntimeError) as error:
        print(error)
        raise SystemExit(3)
