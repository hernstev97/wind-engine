#!/usr/bin/env python3
"""Measure 30 real scene reloads and 30 fresh three-view rendercheck processes."""

import argparse
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import time

import numpy as np

from headless_window import isolate_window_tests, require_nested

from verify_gpu import (AREA, ROOT, SCENE, SIZE, VIEWS, Proof, check, decode, live_metrics, marker,
                        motion_metrics, response, save, sha, verify_views)
from window_probe import Window


def p95(samples):
    return sorted(samples)[math.ceil(len(samples) * .95) - 1]


def reloads(proof):
    """Observe alternate sides of the editor, counting only displayed revisions."""
    output = proof.out / "reloads"
    source = proof.out / "reload.json"
    pending = source.with_suffix(".pending")
    scene = json.loads(SCENE.read_text())
    source.write_bytes(SCENE.read_bytes())
    original = decode(proof.out / "before/view-0/rgb.png")
    command = [proof.bin / "wind_editor", source, "--tick", "0", "--watch", "--out", output]
    item = next(c for c in scene["commands"] if c["id"] == "east")
    samples = []
    with subprocess.Popen(command, env=require_nested(proof.env), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True) as editor:
        window = Window(editor)
        try:
            window.wait(lambda p: np.array_equal(p[AREA], original[AREA]))
            for i in range(30):
                left = i % 2 == 0
                start = time.perf_counter_ns()
                item["position_mm"] = [-2550 - i * 10, 1900, 0] if left else [2280 + i * 10, 350, 0]
                save(pending, scene)
                pending.replace(source)

                def changed(frame):
                    band = marker(frame)
                    a, b = band[:, :460].sum(), band[:, 600:].sum()
                    return (a > 125 and b < 10) if left else (b > 125 and a < 10)

                image = window.wait(changed)
                elapsed = (time.perf_counter_ns() - start) / 1e6
                rows, cols = np.nonzero(marker(image))
                samples.append({"position_mm": item["position_mm"], "ms": elapsed,
                                "observed_px": [float(cols.mean()), float(rows.mean() + 70)]})
        finally:
            window.close()
            try:
                out, err = editor.communicate(timeout=8)
            except subprocess.TimeoutExpired:
                editor.terminate()
                raise
    report = response(subprocess.CompletedProcess(command, editor.returncode, out, err), 0, "OK")
    live_metrics(report)
    usage = report["reload_vram_bytes"]
    check(len(usage) == report["scene_reloads"] == 30 and report["rejected_reloads"] == 0,
          "Not all edits were displayed")
    check(all(0 < sample <= report["vram_peak_bytes"] for sample in usage), "Invalid VRAM history")
    medians = [statistics.median(usage[i:i + 5]) for i in range(0, 30, 5)]
    drift = max(medians) - min(medians)
    duration = p95([s["ms"] for s in samples])
    result = {"command": list(map(str, command)), "exit": editor.returncode, "samples": samples,
              "nearest_rank_p95_ms": duration, "vram_bytes": usage, "median_groups": medians,
              "drift_bytes": drift, "peak_bytes": report["vram_peak_bytes"]}
    save(proof.out / "reloads.json", result)
    print(f"Marker reloads P95 {duration:.2f} ms, VRAM median spread {drift} B", flush=True)
    if duration > 250 or drift > 64 * 1024**2 or all(a < b for a, b in zip(medians, medians[1:])):
        raise SystemExit(4)
    return result


def cold_starts(proof, scene=SCENE, poses=VIEWS, verify=verify_views, motion=motion_metrics,
                moving_views=(0, 1, 2)):
    # No performance series without separately validated render, sync probe and motion checks.
    reference = json.loads((proof.out / "before/report.json").read_text())
    live_metrics(reference, validated=True)
    motion(reference)
    series = []
    fingerprints = set()
    for tick in range(31):
        folder = proof.out / ("warmup" if not tick else f"start-{tick:02}")
        report, ms = proof.capture(scene, folder, "--tick", str(tick), "--verify-motion")
        live_metrics(report)
        motion(report)
        check(report["tick"] == report["motion_tick"] == tick, "Wrong simulation time")
        check(report["hashes"]["binary"] == reference["hashes"]["binary"] and
              report["device"] == reference["device"], "Benchmark configuration changed")
        # Timed process already encoded and decoded every PNG. Recheck all files independently.
        views = verify(folder, report)
        # Only cameras with the moving object in frame must change at every tick.
        for index in moving_views:
            view = views[index]
            for name in ("rgb.png", "id.u32.bin", "depth.f32.bin"):
                digest = view["files_sha256"][name]
                check(digest not in fingerprints, f"Stale {name} in {folder}")
                fingerprints.add(digest)
        if tick == 0:
            check(report["hashes"] == reference["hashes"], "Validation changed the reference")
            warmup_ms = ms
            continue
        fields = ["exit_code", "tick", "world_hash", "changed_moving_pixels", "tip_displacement_m",
                  "displacement_m", "motion_sample_ticks",
                  "vram_used_bytes", "vram_peak_bytes", "vram_budget_bytes", "budget_checks"]
        series.append({**{k: report[k] for k in fields}, "wall_ms": ms,
                       "gpu_ms": [v["gpu_ms"] for v in report["views"]],
                       "rgb_sha256": [v["files_sha256"]["rgb.png"] for v in views],
                       "report_sha256": sha(folder / "report.json")})
        print(f"{tick:02}  {ms:.2f} ms  {report['changed_moving_pixels']} moving pixels", flush=True)
    check(len(series) == 30 and len({s["world_hash"] for s in series}) == 30,
          "Missing or duplicate benchmark results")
    duration = p95([s["wall_ms"] for s in series])
    print(f"30 rendercheck starts P95 {duration:.2f} ms", flush=True)
    result = {"device": reference["device"], "image_size": SIZE, "views": 3,
              "msaa": reference["samples"], "budget_source": reference["budget_source"],
              "warmup_ms_excluded": warmup_ms, "validation_during_series": False,
              "timing": "spawn through process exit, including write and LodePNG readback",
              "scene_sha256": sha(scene), "views_sha256": sha(poses),
              "binaries_sha256": proof.binaries, "samples": series, "nearest_rank_p95_ms": duration,
              "limit_ms_exclusive": 2000, "peak_bytes": max(s["vram_peak_bytes"] for s in series),
              "minimum_headroom_bytes": min(s["vram_budget_bytes"] - s["vram_peak_bytes"]
                                            for s in series)}
    save(proof.out / "capture.json", result)
    if duration >= 2000:
        raise SystemExit(4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new directory for all raw captures")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--clip", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    isolate_window_tests(args.out)
    proof = Proof(args.bin, args.out)
    proof.run(args.clip)
    reloads(proof)
    cold_starts(proof)
    check(proof.binaries == {name: sha(proof.bin / name) for name in proof.binaries},
          "Binaries changed during benchmark")
    save(proof.out / "commands.json", proof.events)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, TimeoutError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
