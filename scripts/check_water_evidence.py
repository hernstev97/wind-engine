#!/usr/bin/env python3
"""Recompute the live water measurements from saved files. Uses no graphics runtime."""

import argparse
import json
from pathlib import Path
import sys

import numpy as np

from bench_capture import p95
from bench_editor import verify_gameplay
from editor_window import check, decoded, safe_gpu, sha
from grass_bench import budgets
from terrain_pixels import verify_views
from verify_grass import same_scene
from water_pixels import (View, angles, caustics, guard, read, rock_contact, shore,
                          transmission, waves)


def load(path):
    return json.loads(path.read_text())


def measurements(root):
    top, dry = root/"lake/view-2", root/"dry/view-2"
    result = {"visibility": transmission(View(top), dry, root/"no-absorption/view-2",
                                         root/"no-refraction/view-2", read(top.parent))}
    for key in ("msaa", "single"):
        result[key] = guard(View(root/key/"view-1"), root/(key+"-straight")/"view-1", read(root/key))
    result["bank"] = shore(View(root/"detail/view-0"), root/"bank-dry/view-0", root/"no-mirror/view-0")
    result["fresnel"] = angles(View(root/"calm/view-2"), View(root/"calm-detail/view-1"), root/"sky/view-1")
    wind = [View(root/k/"view-0") for k in ("glints", "breeze", "quiet", "still")]
    result["wind"] = waves(*wind, root/"matte/view-0")
    result["caustics"] = caustics(View(top), View(root/"later/view-2"), dry, root/"no-caustics/view-2",
                                  root/"later-off/view-2", View(root/"low/view-2"), root/"low-off/view-2",
                                  root/"no-meniscus/view-2")
    result["stone_contact"] = rock_contact(View(root/"lake/view-1"), root/"no-meniscus/view-1")
    result["terrain"] = verify_views(root/"terrain", read(root/"terrain"))
    wetness = decoded(root/"terrain/view-0/wetness.png")[:, :230, 0]
    result["wet_pixels_in_dry_hollow"] = int((wetness != 0).sum())
    return result


def intervals(benchmark):
    """Reconcile the four measured stages with the existing scene and lake budgets."""
    split = benchmark["scene_intervals_ms"]
    passes = benchmark["passes_ms"]
    check(set(split) == {"opaque", "snapshot", "surface", "resolve"} and
          all(len(x) == benchmark["frames"] and min(x) > 0 and np.isfinite(x).all()
              for x in split.values()), "Missing scene stage")
    for label, a, b in (("water", "snapshot", "surface"), ("scene", "opaque", "resolve")):
        check(np.allclose(np.add(split[a], split[b]), passes[label], rtol=0, atol=1e-8),
              f"Unaccounted GPU work in {label}")
    total = np.add(passes["reflection"], passes["water"])+benchmark["field_upload_ms"]
    return dict(stages_p95_ms={k: p95(v) for k, v in split.items()},
                lake_plus_frame_resolve_p95_ms=float(p95(total+split["resolve"])))


def timings(root):
    data = []
    trajectory = None
    for index in range(4):
        for grass in (False, True):
            validated = index == 0
            name = f"{index}-{'grass' if grass else 'bare'}"
            report = load(root/(name+".json"))
            if grass:
                result = budgets(report, validated, True)
                if not validated:
                    median_ms = result["post_p50_ms"]
            else:
                median_ms = verify_gameplay(report, validated, True)
            b = report["benchmark"]
            heap = b["heap"]
            check(heap["steady_calls"] == 0 and heap["setup_calls"] > 0 and
                  heap["frames"] == (598 if validated else 2098) and
                  b["bridge"]["min_clearance_m"] > 5 and min(b["water_pixels"]) > 30000 and
                  all(report[key] for key in ("wind", "water", "refraction", "caustics", "absorption")),
                  "No active lake or failed allocation probe")
            if validated:
                continue
            path = (b["ball_x_m"], b["ball_y_m"])
            if trajectory is None:
                trajectory = path
            check(b["route_ticks"] == 600 and path == trajectory and
                  all(len(values) == 1800 for values in path), "Mismatched A/B physics trajectories")
            passes = b["passes_p95_ms"]
            check(b["fps"] >= (100 if grass else 250) and b["gpu_p95_ms"] <= 8 and
                  max(b["frame_ms"]) < 33.33 and
                  0 < b["water_p95_ms"] <= 1 and passes["water"] > 0 and passes["reflection"] > 0 and
                  passes["scene"] <= 1.8 and passes["shadows"] <= 1.1 and passes["cull"] <= .6,
                  f"1080p budget exceeded in {name}")
            row = {k: b[k] for k in ("fps", "gpu_p95_ms", "passes_p95_ms", "water_p95_ms",
                                      "post_p95_ms", "water_pixels", "heap", "min_headroom_bytes")}
            row.update(name=name, grass=grass, post_p50_ms=median_ms, frame_max_ms=max(b["frame_ms"]),
                       peak_bytes=report["vram_peak_bytes"], **intervals(b))
            data.append(row)
    return data


def controls(root, data):
    expected = measurements(root)
    expected["changed"] = {}
    for key in ("water", "absorption", "refraction", "caustics", "meniscus", "reflection", "wind", "glints"):
        diff = read(root/"diff"/key)
        check(diff["code"] == "DIFFERENCE" and diff["exit_code"] == 3 and diff["changed_pixels"] > 1000,
              f"Missing isolation for {key}")
        expected["changed"][key] = diff["changed_pixels"]
    check(expected == data["optics"] == load(root/"optics.json"), "Stale optical measurements")
    check(load(root/"preflight.json")["status"] == "PASS" and
          load(root/"negative.json")["exit_code"] == 3, "Missing wet or dry preflight")
    for key, name in (("absorption", "no-absorption"), ("refraction", "no-refraction"),
                      ("meniscus", "no-meniscus"), ("water", "dry"), ("caustics", "no-caustics"),
                      ("reflections", "sky"), ("specular", "matte"), ("wind", "quiet")):
        on, off = read(root/"lake"), read(root/name)
        safe_gpu(off)
        check(on[key] and not off[key] and on["motion_tick"] == off["motion_tick"] == 244 and
              on["world_hash"] == off["world_hash"], f"Wrong {key} control")
    check(read(root/"single")["samples"] == 1 and read(root/"msaa")["samples"] == 4,
          "Missing sample mode")


def editor(root, data):
    edits = root/"edits"
    history = [(edits/"island", edits/"stop")]
    for name in ("large", "small", "island"):
        history.extend(((edits/"before", edits/(name+"Undo")), (edits/name, edits/(name+"Redo"))))
    for a, b in history:
        same_scene(a, b)
        for file in ("opaque-depth.f32.bin", "opaque-id.u32.bin", "water-optics.u32.bin", "wetness.png"):
            check(sha(a/file) == sha(b/file), f"Water history mismatch in {b}")
    for key, sub in (("edits", "edits"), ("physics_parity", "physics")):
        for step in data[key]["byte_identical_rgb"]:
            check(sha(root/sub/step/"rgb.png") == sha(root/(sub+"-rgb")/step/"rgb.png"),
                  f"Readback affected {step}")
    feedback = data["feedback"]
    start, seen, decoded_ns = feedback["monotonic_ns"]
    check(0 < (seen-start)/1e6 == feedback["e2e_change_to_window_ms"] <= 250 and
          seen < decoded_ns and (decoded_ns-start)/1e6 == feedback["e2e_change_to_png_ms"] < 2000 and
          feedback["before"][0]+1 == feedback["after"][0] and feedback["stale_rejected"],
          "Edit feedback did not reach both outputs")
    movie = data["movie"]
    check(sha(root/"window.mp4") == movie["sha256"] and
          sha(root/"film/window.mp4") == movie["original_sha256"] and
          movie["frames"] == read(root/"film")["presented_frames"] and movie["pan_changes"] > 60,
          "Changed video or timeline")
    for step, sample in movie["decoded"].items():
        row = read(root/"film"/step)
        check(row["frame"] == sample["frame"] and row["motion_tick"] == sample["tick"] and
              sample["rgb_mae"] < 5, "Invalid decoded frame")
    for key in ("gust-film", "calm-film"):
        check(sha(root/key/"window.mp4") == data["glints"][key]["sha256"], "Changed wind video")


def comparisons(root, data):
    from water_compare import BASE, LOAD_CONTROL, SETS
    check(load(root/"comparison.json") == data, "Missing comparison")
    for key, commit in (("base", BASE), ("matched", LOAD_CONTROL), ("calm", None)):
        if commit:
            check(data[key]["commit"] == commit, "Wrong comparison commit")
        for group, labels in SETS.items():
            if not commit and group != "optics":
                continue
            for label, shot in zip(labels, ("wide", "shore", "steep"), strict=True):
                pair = (data[key]["pairs"] if commit else data[key])[label]
                for when, suffix in (("old", "before"), ("new", "after")):
                    source = root/f"{key}-{when}-{group}"/shot
                    image = root/"comparison"/key/f"{label}-{suffix}.png"
                    check(sha(image) == pair[suffix] == sha(source/"scene.png") and
                          read(source)["motion_tick"] == pair["tick"] and
                          read(source)["camera_pose"] == pair["camera"], f"Mismatched {image}")


def verify(root, binaries, compare, desktop):
    data = load(root/"water.json")
    log = load(root/"commands.json")
    check(data["status"] == "PASS" and not data["preflight_only"], "Incomplete proof")
    if binaries:
        for name in ("wind_editor", "rendercheck", "rendercheck_allocations", "worldctl", "ball_tests"):
            check(sha(binaries/name) == log["binary_sha256"][name], f"Stale {name}")
    clients = [e["command"] for e in log["commands"] if Path(e["command"][0]).name == "wind_editor"]
    check(clients and all({"--headless", "--script"} <= set(c) for c in clients), "Non-native editor")
    if desktop or (root/"desktop.json").exists():
        audit = load(root/"desktop.json")
        check(audit["backend"] == "native" and audit["new_wind_windows"] == audit["launcher_exit"] == 0
              and audit["during_samples"] and set(audit["sources"]) == set(audit["nonempty_client_lists"])
              and all(n == 0 for source in audit["wind_engine_windows"].values() for n in source.values()),
              "Host client or inactive observer")
    controls(root, data)
    editor(root, data)
    check(timings(root/"gameplay") == data["gameplay"] == load(root/"gameplay/summary.json"),
          "Stale timing summary")
    if compare or "comparison" in data:
        comparisons(root, data["comparison"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--bin", type=Path, help="check the release binary hashes")
    parser.add_argument("--compare", action="store_true", help="require both historical controls")
    parser.add_argument("--desktop", action="store_true", help="require the host observer receipt")
    args = parser.parse_args()
    try:
        verify(args.folder, args.bin, args.compare, args.desktop)
        print("PASS", args.folder)
    except (RuntimeError, ValueError, OSError, KeyError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
