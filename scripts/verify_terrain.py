#!/usr/bin/env python3
"""Exercise real terrain edits in the mapped editor and fresh Vulkan processes."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import time

import numpy as np
from PIL import Image, ImageDraw

from headless_window import isolate_window_tests, require_nested

from bench_capture import cold_starts, p95
from pbr_readback import matches_scene
from terrain_pixels import (CONTROLS, EDIT, JOINS, SCENE, VIEWS, compare_effect, compare_projection,
                            planes, verify_views)
from verify_gpu import AREA, MOVING, ROOT, Proof, check, decode, live_metrics, motion_metrics, response, save, sha
from window_probe import Window


def editor_run(proof, source, tag, observe, *args):
    command = [proof.bin / "wind_editor", source, "--views", VIEWS, "--watch", "--out", proof.out / tag, *args]
    for attempt in range(21):
        started = time.perf_counter_ns()
        with subprocess.Popen(command, env=require_nested(proof.env), text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as editor:
            window = Window(editor)
            try:
                try:
                    window.wait(lambda p: p[500:520, 20:220].max() > 180)
                except RuntimeError:
                    if editor.returncode not in (4, 5):
                        raise
                else:
                    observed = observe(window)
            finally:
                window.close()
                try:
                    out, err = editor.communicate(timeout=10)
                except subprocess.TimeoutExpired:
                    editor.terminate()
                    raise
        event = {"command": list(map(str, command)), "exit": editor.returncode,
                 "ms": (time.perf_counter_ns() - started) / 1e6}
        proof.events.append(event)
        if editor.returncode == 5 and attempt < 20 and json.loads(out).get("code") == "GPU_BUSY":
            event["code"] = "GPU_BUSY"
            time.sleep(.5)
            continue
        (proof.out / f"{tag}.stderr.txt").write_text(err)
        report = response(subprocess.CompletedProcess(command, editor.returncode, out, err), 0, "OK")
        check(report == json.loads((proof.out / tag / "report.json").read_text()), "Editor report mismatch")
        event.update(code=report["code"], world_hash=report["world_hash"])
        live_metrics(report, validated="--validate" in args)
        return report, observed


def feedback(proof):
    root = proof.out
    scene = root / "scene.json"
    scene.write_bytes(SCENE.read_bytes())
    original, _ = proof.invoke("worldctl", "validate", scene, "--if-revision", "8")
    save(root / "initial.json", original)
    flags = ["--tick", "0", "--validate", "--verify-motion"]
    before, _ = proof.capture(scene, root / "before", *flags)
    live_metrics(before, validated=True)
    motion_metrics(before)
    check(before["world_hash"] == original["world_hash"] and before["revision"] == 8, "Initial revision")
    before_files = verify_views(root / "before", before)
    old = decode(root / "before/view-0/rgb.png")
    prior_ids, prior_depth = planes(root / "before/view-0")

    def change(window):
        first = window.wait(lambda p: matches_scene(p, old))
        busy, ms = proof.invoke("rendercheck", "--out", root / "busy", expected=5, code="GPU_BUSY", timeout=2)
        check(ms < 2000 and not busy["device"] and not (root / "busy").exists(), "Lock not exclusive")
        # No animation, camera or HUD changes can account for the observed in-scene transition.
        region = np.s_[215:380, 400:580]
        start = time.perf_counter_ns()
        result, _ = proof.invoke("worldctl", "apply", scene, EDIT, "--if-revision", "8")
        new = window.wait(lambda p: np.count_nonzero(np.any(p[region] != first[region], axis=2)) > 4000)
        return start, (time.perf_counter_ns() - start) / 1e6, result, first, new, ms

    editor, observed = editor_run(proof, scene, "editor", change, "--tick", "0", "--validate")
    start, to_window, applied, first, new, busy_ms = observed
    # Same clock origin. The GPU lock requires serial editor readback, teardown and capture.
    after, _ = proof.capture(scene, root / "after", *flags)
    rgb = decode(root / "after/view-0/rgb.png")
    changed = np.any(old[AREA] != rgb[AREA], axis=2)
    check(changed.sum() > 4000 and matches_scene(new, rgb),
          "Stale image or displayed pixels disagree with offscreen")
    to_png = (time.perf_counter_ns() - start) / 1e6
    Image.fromarray(first).save(root / "window-before.png")
    Image.fromarray(new).save(root / "window-after.png")
    save(root / "applied.json", applied)
    live_metrics(after, validated=True)
    motion_metrics(after)
    restarted, _ = proof.invoke("worldctl", "validate", scene, "--if-revision", "9")
    save(root / "restarted.json", restarted)
    check(before["world_hash"] != applied["world_hash"] == editor["world_hash"] ==
          after["world_hash"] == restarted["world_hash"], "World revision mismatch")
    check(applied["mesh_hashes"] == restarted["mesh_hashes"] and all(
        a != b for a, b in zip(original["mesh_hashes"], applied["mesh_hashes"], strict=True)),
        "Missing chunk change or unstable mesh after restart")
    check(editor["scene_reloads"] == 1 and editor["rejected_reloads"] == 0
          and editor["presented_frames"] >= 2, "Watch failed")
    check(all(r["revision"] == 9 and r["tick"] == 0 for r in [applied, restarted, editor, after]),
          "Wrong revision or tick")
    check(np.array_equal(decode(root / "editor/view-0/window.png"), rgb), "Swapchain mismatch")
    after_files = verify_views(root / "after", after)
    for name, digest in after_files[0]["files_sha256"].items():
        check(sha(root / "editor/view-0" / name) == digest, f"Editor attachment mismatch: {name}")
    ids, depth = planes(root / "after/view-0")
    tower = before["object_ids"]["tower"]
    for obj in [tower, tower | MOVING]:
        check(np.array_equal(ids == obj, prior_ids == obj), "Moving reference changed at fixed tick")
    lifted = (prior_ids == 2) & (ids == 1)
    check(lifted.sum() > 2000 and np.median(prior_depth[lifted] - depth[lifted]) > 1, "No island")
    result = {"e2e_change_to_window_ms": to_window, "e2e_change_to_png_ms": to_png,
              "gpu_busy_ms": busy_ms, "changed_scene_pixels": int(changed.sum()),
              "water_to_terrain_pixels": int(lifted.sum()),
              "median_forward_depth_change_m": float(np.median(prior_depth[lifted] - depth[lifted])),
              "before": {"world_hash": before["world_hash"], "revision": 8, "views": before_files},
              "after": {"world_hash": after["world_hash"], "revision": 9, "views": after_files},
              "editor": {"world_hash": editor["world_hash"], "presented": editor["presented_frames"],
                         "window_sha256": sha(root / "window-after.png")},
              "changed_scene_rows": [70, 459], "window_comparison": "all rows outside editor overlays"}
    save(root / "feedback.json", result)
    print(f"Window {to_window:.2f} ms, decoded PNG {to_png:.2f} ms, {lifted.sum()} water to land", flush=True)
    proof.invoke("rendercheck", "--out", root / "before", expected=2, code="OUTPUT_EXISTS")
    check(verify_views(root / "before", before) == before_files, "Stale capture was overwritten")
    return before, after


def joins(proof, references):
    result = []
    for label, scene, ref in zip(("before", "after"), (SCENE, proof.out / "scene.json"),
                                 references, strict=True):
        folder = proof.out / f"joins-{label}"
        report, _ = proof.capture(scene, folder, "--tick", "0", "--validate", views=JOINS)
        live_metrics(report, validated=True)
        check(report["world_hash"] == ref["world_hash"], "Wrong revision in seam views")
        for index in range(3):
            ids, depth = planes(folder / f"view-{index}")
            center = np.s_[170:370, 380:580]
            check(np.isin(ids[center], [1, 2]).all() and (depth[center] > .2).all(),
                  "Gap in a junction view")
        ids, depth = planes(folder / "view-0")
        check(ids[270, 480] == (2 if label == "before" else 1), "Junction was not lifted")
        result.append({"revision": report["revision"], "center_depth_m": float(depth[270, 480]),
                       "center_id": int(ids[270, 480])})
    # Flood fill only an in-memory copy of the binary ID mask, never an evidence image.
    mask = Image.fromarray((ids == 1).astype(np.uint8)).copy()
    ImageDraw.floodfill(mask, (480, 270), 2)
    y, x = np.where(np.array(mask) == 2)
    check(x.size > 2000 and min(x.min(), y.min(), 959 - x.max(), 539 - y.max()) > 10,
          "The raised junction is connected to the mainland")
    result[1]["island_area_pixels"] = int(x.size)
    return result


def effects(proof, reference):
    results = {}
    rejected = proof.out / "no-motion"
    proof.invoke("rendercheck", "capture", SCENE, "--verify-motion", "--no-motion", "--out", rejected,
                 expected=3, code="INACTIVE_MOTION", label="TERRAIN_STOPPED")
    check(not rejected.exists(), "Inactive terrain capture was published")
    for effect in CONTROLS:
        flag = "no-" + effect.replace("_", "-")
        folder = proof.out / flag
        report, _ = proof.capture(SCENE, folder, "--tick", "0", "--validate", "--" + flag)
        live_metrics(report, validated=True)
        check(report["world_hash"] == reference["world_hash"] and
              all(report[key] == (key != effect) for key in CONTROLS),
              "Wrong effect comparison")
        results[effect] = [compare_effect(effect, proof.out / "before" / f"view-{i}",
                                           folder / f"view-{i}", view)
                           for i, view in enumerate(report["views"])]
    for name, args in [("cone", []), ("xy-only", ["--no-triplanar"])]:
        report, _ = proof.capture(Path("tests/render/cone.json"), proof.out / name, "--validate",
                                  "--tick", "0", *args, views=Path("tests/render/cone_views.json"))
        live_metrics(report, validated=True)
    results["projection"] = compare_projection(proof.out / "cone", proof.out / "xy-only")
    return results


def reloads(proof):
    source = proof.out / "shore.json"
    pending = source.with_suffix(".pending")
    source.write_bytes(SCENE.read_bytes())
    scene = json.loads(source.read_text())
    lake = next(c for c in scene["commands"] if c["op"] == "lake")
    old = decode(proof.out / "before/view-0/rgb.png")
    samples = []

    def edit(window):
        previous = window.wait(lambda p: matches_scene(p, old))
        for i in range(30):
            # Two disjoint ranges give a large visible change on every edit.
            band = (670 if i % 2 else 120) + 4 * i
            start = time.perf_counter_ns()
            lake["wet_band_mm"] = band
            save(pending, scene)
            pending.replace(source)
            frame = window.wait(lambda p: np.count_nonzero(p[AREA] != previous[AREA]) > 12000)
            ms = (time.perf_counter_ns() - start) / 1e6
            pixels = int(np.any(frame[AREA] != previous[AREA], axis=2).sum())
            samples.append({"wet_band_mm": band, "ms": ms, "changed_rgb_pixels": pixels,
                            "frame_sha256": hashlib.sha256(frame[AREA].tobytes()).hexdigest(),
                            "scene_sha256": sha(source)})
            previous = frame
        return previous

    report, last = editor_run(proof, source, "reloads", edit, "--tick", "0")
    usage = report["reload_vram_bytes"]
    check(len(usage) == report["scene_reloads"] == 30 and report["rejected_reloads"] == 0,
          "Did not display thirty changed shores")
    check(all(0 < sample <= report["vram_peak_bytes"] for sample in usage), "Invalid VRAM history")
    for key in ["scene_sha256", "frame_sha256"]:
        check(len({s[key] for s in samples}) == 30, f"Repeated {key}")
    check(matches_scene(last, decode(proof.out / "reloads/view-0/rgb.png")),
          "Last shoreline not presented")
    medians = [statistics.median(usage[i:i + 5]) for i in range(0, 30, 5)]
    drift = max(medians) - min(medians)
    duration = p95([s["ms"] for s in samples])
    save(proof.out / "reloads.json", {"samples": samples, "nearest_rank_p95_ms": duration,
                                      "vram_bytes": usage, "median_groups": medians,
                                      "drift_bytes": drift, "peak_bytes": report["vram_peak_bytes"]})
    print(f"Shore reload P95 {duration:.2f} ms, VRAM median spread {drift} B", flush=True)
    if duration > 250 or drift > 64 * 1024**2 or all(a < b for a, b in zip(medians, medians[1:])):
        raise SystemExit(4)


def clip(proof):
    source = proof.out / "motion.json"
    source.write_bytes(SCENE.read_bytes())
    frames = []
    times = []

    def record(window, edits):
        start = time.perf_counter()
        for index in range(60):
            remaining = start + index / 24 - time.perf_counter()
            if remaining > 0:
                time.sleep(remaining)
            if index == 24:
                # The CLI syncs its save to disk. Keep sampling the actual
                # client during that wait instead of catching up in a burst.
                applied = edits.submit(proof.invoke, "worldctl", "apply", source, EDIT,
                                       "--if-revision", "8")
            # The compositor can expose an incomplete edge during mapping.
            # As in the outdoor proof, wait for a fresh, fully visible sample.
            frame = window.wait(lambda p: p[500:520, 20:220].max() > 180, timeout=.25)
            times.append((time.perf_counter() - start) * 1000)
            frames.append(frame.tobytes())
        return applied.result()

    with ThreadPoolExecutor(max_workers=1) as edits:
        report, (result, ms) = editor_run(proof, source, "motion", lambda w: record(w, edits), "--validate")
    first, last = (np.frombuffer(frame, np.uint8).reshape(540, 960, 3) for frame in (frames[0], frames[-1]))
    region = np.s_[215:380, 400:580]
    changed = int(np.any(first[region] != last[region], axis=2).sum())
    check(report["revision"] == result["revision"] == 9 and report["world_hash"] == result["world_hash"]
          and report["scene_reloads"] == 1 and len(set(frames)) >= 44 and changed > 4000,
          "Clip missing live edit or motion")
    command = ["ffmpeg", "-v", "error", "-hwaccel", "none", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size",
               "960x540", "-framerate", "24", "-i", "-", "-c:v", "libx264", "-pix_fmt", "yuv420p",
               "-crf", "16", proof.out / "window.mp4"]
    subprocess.run(command, input=b"".join(frames), check=True)
    save(proof.out / "clip.json", {"command": list(map(str, command)), "exit": 0, "wall_ms": times,
                                   "distinct_frames": len(set(frames)), "apply_before_frame": 24,
                                   "apply_ms": ms, "changed_island_region_pixels": changed})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=Path("runs") / f"terrain-{time.time_ns()}")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--bench", action="store_true", help="30 shore edits and 30 fresh processes")
    parser.add_argument("--clip", action="store_true", help="record 60 frames from the mapped client")
    args = parser.parse_args()
    os.chdir(ROOT)
    isolate_window_tests(args.out)
    proof = Proof(args.bin, args.out, VIEWS)
    try:
        if args.clip:
            clip(proof)
        proof.negative()
        references = feedback(proof)
        save(proof.out / "joins.json", joins(proof, references))
        save(proof.out / "effects.json", effects(proof, references[0]))
        if args.bench:
            reloads(proof)
            cold_starts(proof, SCENE, VIEWS, verify_views, moving_views=(0,))
        check(proof.binaries == {name: sha(proof.bin / name) for name in proof.binaries},
              "Binaries changed during verification")
        print("Verified", proof.out)
    finally:
        save(proof.out / "checks.json", {"workload": "terrain", "terrain_revision": 2,
                                         "binaries": proof.binaries,
                                         "commands": proof.events})


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, TimeoutError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
