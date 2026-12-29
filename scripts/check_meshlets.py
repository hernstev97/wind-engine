#!/usr/bin/env python3
"""Offline verification of native cliff sequences and independent benchmark launches."""
import argparse
import hashlib
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image

from verify_gpu import check

SAMPLES = 1800
ROCK = 6


def counters(m):
    check(all(type(x) is int and x >= 0 for x in m.values()), "Invalid cluster counter")
    selected = m["candidates"] - m["lod_rejected"]
    check(m["source_triangles"] >= 5_000_000 and 0 < m["triangles"] <= 124*m["visible"]
          and m["recovered"] <= m["deferred"] and m["transitions"] <= selected
          and selected == m["lod0"] + m["lod1"] + m["lod2"]
          and selected == m["visible"] + m["frustum"] + m["cone"] + m["deferred"] - m["recovered"],
          "Inconsistent GPU visibility partition")
    return selected


def audit(path):
    data = json.loads(path.read_text())
    check(data["backend"] == "native" and data["sources"] and data["during_samples"] > 0
          and data["new_wind_windows"] == data["launcher_exit"] == 0
          and all(data["wind_engine_windows"][source]["during_max"] == 0 for source in data["sources"]),
          f"Missing or invalid window audit {path}")


def report(path, validated=True):
    data = json.loads(path.read_text())
    check(data["device"] == "NVIDIA GeForce RTX 4070 Ti" and data["exit_code"] == 0
          and data["render_width"] == 1920 and data["render_height"] == 1080 and data["samples"] == 1
          and data["validate_sync"] == validated
          and data["validation_errors"] == data["validation_warnings"] == data["sync_errors"] == 0
          and data["vram_budget_bytes"] - data["vram_used_bytes"] >= 2**30
          and 0 < data["vram_peak_bytes"] <= 4*2**30 and data["budget_source"] == "VK_EXT_memory_budget"
          and data["shadow_cascades"] == 3 and not data["meshlet_debug"]
          and all(data[k] for k in ("pcss", "contact_shadows", "gi", "gtao", "fog", "bloom", "clouds",
                                     "auto_exposure", "water", "reflections", "taa", "normal_maps"))
          and len({(c["asset_id"], c["finish"]) for c in data["cliffs"]}) == 24, f"Invalid or inactive scene {path}")
    return data


def plane(folder, row, name, dtype):
    raw = (folder/name).read_bytes()
    check(hashlib.sha256(raw).hexdigest() == row["sha256"][name], f"Stale plane {folder/name}")
    return np.frombuffer(raw, dtype).reshape(1080, 1920)


def compare(ids, depth, ref_ids, ref_depth):
    for labels, z in ((ids, depth), (ref_ids, ref_depth)):
        check(np.isfinite(z).all() and (z >= 0).all() and np.array_equal(z == 0, labels == 0),
              "Invalid foreground depth")
    missing = (ref_depth > 0) & ((depth == 0) | (depth > ref_depth))
    check(not missing.any(), f"Missing visibility at {int(missing.sum())} pixels")
    check(np.array_equal(ids, ref_ids) and np.array_equal(depth, ref_depth), "ID or depth mismatch")


def coverage(folder, row, labels):
    diagnostic = plane(folder, row, "meshlets.u16", "<u2")
    levels = diagnostic & 3
    recovered = int(np.count_nonzero(diagnostic & 4))
    check((diagnostic < 8192).all() and (diagnostic[levels == 0] == 0).all() and np.array_equal(levels != 0, labels == ROCK) and
          np.bincount(levels.ravel(), minlength=4)[1:].tolist() == row["lod_pixels"] and
          recovered == row["recovered_pixels"] and (not recovered or row["meshlets"]["recovered"]),
          "Invalid meshlet coverage plane")
    return diagnostic


def equal_depth_ties(first, second):
    # Call only after a bitwise ID and depth comparison. Different scans
    # intersecting at a D32 tie can win in either indirect execution order.
    different = (first >> 3) != (second >> 3)
    check(not np.any(((first & 3) != (second & 3)) & ~different), "LOD changed on same instance")
    return int(np.count_nonzero(different))


def transition(fractions, changes):
    steps = np.diff(fractions)
    check(len(fractions) == 48 and len(changes) == len(steps) and
          np.isfinite(fractions).all() and np.isfinite(changes).all() and
          0 <= fractions[0] < .05 and .99 <= fractions[-1] <= 1 and
          steps.min() >= -.005 and steps.max() <= .06 and
          sum(.1 < x < .9 for x in fractions) >= 16 and 0 <= min(changes) <= max(changes) <= 3,
          "Abrupt LOD transition or inactive blend")
    return dict(frames=len(fractions), lod0_fraction=fractions, max_step=float(steps.max()),
                max_mean_rgb_delta=max(changes), missing_pixels=0, compared_pixels=len(fractions)*1920*1080)


def lod(root):
    paths = [root/name for name in ("lod", "lod-ref")]
    reports = [report(p/"report.json") for p in paths]
    a, b = reports
    check(a["meshlets_enabled"] and a["hiz_enabled"] and not b["meshlets_enabled"]
          and not b["hiz_enabled"] and a["hashes"]["binary"] == b["hashes"]["binary"]
          and a["world_hash"] == b["world_hash"] and a["cliffs"] == b["cliffs"], "Wrong LOD controls")
    # The camera in valley/lod.json keeps the target scan centred and
    # crosses both endpoints of the LOD1 -> LOD0 blend in 48 frames.
    crop = np.s_[492:588, 888:1032]
    fractions, changes = [], []
    previous = None
    ties = 0
    for i, rows in enumerate(zip(a["views"], b["views"], strict=True)):
        check(rows[0]["camera_pose"] == rows[1]["camera_pose"] and
              rows[0]["motion_tick"] == rows[1]["motion_tick"] and
              counters(rows[0]["meshlets"]) == counters(rows[1]["meshlets"]) == rows[1]["meshlets"]["visible"],
              "Inconsistent LOD reference")
        planes = []
        masks = []
        for path, row in zip(paths, rows, strict=True):
            folder = path/f"view-{i}"
            planes.append((plane(folder, row, "id.u32.bin", "<u4"),
                           plane(folder, row, "depth.f32.bin", "<f4")))
            masks.append(coverage(folder, row, planes[-1][0]))
        compare(*planes[0], *planes[1])
        ties += equal_depth_ties(*masks)
        levels = masks[0][crop] & 3
        check(np.isin(levels, [1, 2]).mean() >= .97, "LOD target outside centre")
        fractions.append(float(np.mean(levels == 1)))
        with Image.open(paths[0]/f"view-{i}/rgb.png") as image:
            rgb = np.asarray(image.convert("RGB"))[crop].astype(float)
        if previous is not None:
            changes.append(float(np.abs(previous-rgb).mean()))
        previous = rgb
    return dict(transition(fractions, changes), equal_depth_instance_ties=ties)


def reveal(root):
    paths = [root/name for name in ("reveal", "no-hiz", "reference")]
    reports = [report(p/"report.json") for p in paths]
    check([(r["meshlets_enabled"], r["hiz_enabled"]) for r in reports] ==
          [(True, True), (True, False), (False, False)], "Wrong reference modes")
    first = reports[0]
    for r in reports:
        check(r["world_hash"] == first["world_hash"] and r["cliffs"] == first["cliffs"]
              and r["hashes"]["binary"] == first["hashes"]["binary"] and len(r["views"]) >= 6,
              "Mismatched sequences")
    recovered = rejected = pixels = recovered_pixels = ties = 0
    directions = []
    for i, rows in enumerate(zip(*(r["views"] for r in reports), strict=True)):
        outputs, masks = [], []
        pose = rows[0]["camera_pose"]
        direction = np.subtract(pose["target_m"], pose["eye_m"])
        directions.append(direction/np.linalg.norm(direction))
        for path, row in zip(paths, rows, strict=True):
            check(row["camera_pose"] == pose and row["motion_tick"] == rows[0]["motion_tick"]
                  and row["rock_pixels"] > 10000 and row["gi_pixels"] > 0, "Camera or scene mismatch")
            folder = path/f"view-{i}"
            outputs.append((plane(folder, row, "id.u32.bin", "<u4"),
                            plane(folder, row, "depth.f32.bin", "<f4")))
            masks.append(coverage(folder, row, outputs[-1][0]))
            pixels += outputs[-1][0].size
        recovered_pixels += rows[0]["recovered_pixels"]
        for output in outputs[:-1]:
            compare(*output, *outputs[-1])
        ties += equal_depth_ties(masks[0], masks[-1])
        equal_depth_ties(masks[1], masks[-1])
        a, b, c = (r["meshlets"] for r in rows)
        check(counters(a) == counters(b) == counters(c) == c["visible"] and
              a["frustum"] == b["frustum"] > 0 and a["cone"] == b["cone"] > 0 and
              b["deferred"] == c["deferred"] == 0 and b["visible"] >= a["visible"]
              and a["triangles"] <= b["triangles"] < c["triangles"], "Inactive culling control")
        recovered += a["recovered"]
        rejected += a["deferred"] - a["recovered"]
    turn = math.degrees(math.acos(np.clip(np.dot(directions[0], directions[-1]), -1, 1)))
    check(turn > 60 and recovered_pixels > 0 and recovered > 0 and rejected > 0, "No rapid disocclusion")
    return dict(frames=len(directions), turn_deg=turn, recovered=recovered, occluded=rejected,
                reference_pixels=pixels//3, recovered_pixels=recovered_pixels, missing_pixels=0, id_differences=0, depth_differences=0, equal_depth_instance_ties=ties)


def launch(path, binary):
    data = report(path, False)
    b = data["benchmark"]
    check(b["binary"] == binary and data["meshlets_enabled"] and data["hiz_enabled"]
          and b["frames"] == len(b["meshlets"]) == b["moving_frames"] == SAMPLES
          and b["warmup"] == 300 and data["taa_frames"] >= SAMPLES and b["camera_from"] != b["camera_to"]
          and min(b["rock_pixels"]) > 10000 and min(b["gi_pixels"]) > 0 and min(b["water_pixels"]) > 0
          and b["bloom_levels"] == 4 and b["fog_froxels"] > 0 and b["exposure_samples"] > 0
          and b["min_headroom_bytes"] >= 2**30 and b["heap"]["steady_calls"] == 0
          and b["heap"]["setup_calls"] > 0 and b["heap"]["frames"] >= SAMPLES
          and data["budget_checks"] >= 2100 and min(b["contact_ms"]) > 0 and min(b["gi_ms"]) > 0
          and min(b["fog_ms"]) > 0 and b["changed_ball_pixels"] > 200, "Inactive or invalid benchmark")
    check(0 < b["fps"] <= SAMPLES*1000/sum(b["frame_ms"])*1.01, "Inconsistent frame rate")
    selected = sum(map(counters, b["meshlets"]))
    totals = {k: sum(m[k] for m in b["meshlets"]) for k in b["meshlets"][0]}
    occluded = totals["deferred"] - totals["recovered"]
    gain = (occluded + totals["cone"])/(selected-totals["frustum"])
    check(gain > .10 and min(occluded, totals["recovered"], totals["transitions"], totals["cone"]) > 0,
          "Insufficient rejection beyond frustum")
    def percentile(key, p):
        samples = b[key]
        check(len(samples) == SAMPLES and np.isfinite(samples).all() and min(samples) > 0,
              "Invalid timing samples")
        return sorted(samples)[math.ceil(p*SAMPLES)-1]
    gpu, frame = percentile("gpu_ms", .95), percentile("frame_ms", .99)
    check(gpu == b["gpu_p95_ms"] and frame == b["frame_p99_ms"], "Invalid timing ranks")
    return dict(fps=b["fps"], gpu_p95_ms=gpu, frame_p99_ms=frame, vram_bytes=data["vram_peak_bytes"],
                heap=b["heap"]["steady_calls"], selected=selected, additional_fraction=gain,
                occluded=occluded, recovered=totals["recovered"], culled_fraction=1-totals["visible"]/selected,
                source_triangles=min(m["source_triangles"] for m in b["meshlets"]),
                passed=b["fps"] >= 100 and gpu <= 8 and frame <= 16.67)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--benchmark", action="store_true")
    args = parser.parse_args()
    root = args.root
    labels = ["reveal", "no-hiz", "reference", "lod", "lod-ref"]
    if args.benchmark:
        labels += ["sync", "launch-1", "launch-2", "launch-3"]
    for label in labels:
        audit(root/f"{label}.desktop.json")
    result = {"reveal": reveal(root), "lod": lod(root), "native_audits": len(labels)}
    if args.benchmark:
        sync = report(root/"sync.json")
        binary = sync["benchmark"]["binary"]
        check(counters(sync["meshlets"]) > 0 and sync["meshlets_enabled"] and sync["hiz_enabled"]
              and 0 < sync["meshlets"]["recovered"] < sync["meshlets"]["deferred"]
              and sync["taa_frames"] >= 300 and sync["benchmark"]["heap"]["steady_calls"] == 0,
              "Missing validated motion")
        traces = [root/f"launch-{i}.json" for i in range(1, 4)]
        check(len({tuple(json.loads(p.read_text())["benchmark"]["gpu_ms"]) for p in traces}) == 3,
              "Duplicate launches")
        result["launches"] = [launch(path, binary) for path in traces]
    print(json.dumps(result, indent=2, allow_nan=False))
    if not all(row["passed"] for row in result.get("launches", [])):
        raise SystemExit(4)


if __name__ == "__main__":
    main()
