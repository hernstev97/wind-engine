#!/usr/bin/env python3
"""WIND-31. Validate the hero, then time three independent native Showcase launches."""
import argparse
import json
from pathlib import Path

import numpy as np

from bench_atmosphere import Bench, TOOL
from bench_capture import p95
from check_water_evidence import load
from editor_window import check, safe_gpu, save, sha
from gpu_timing import partition
from headless_window import audit_native_tests
from post_budget import post_median
from verify_headless import preflight

ROUTE = ("capture", "--headless", "--showcase")
# Sample-zero IDs from the scene attachment, before the editor overlay.
TARGETS = {"robot": (7, 500), "water": (2, 1000), "falls": (9, 1000),
           "spray": (10, 1), "grass": (5, 100)}
PLANES = ("rgb.png", "id.u32.bin", "depth.f32.bin")


def pilot_hashes(root):
    return {name: sha(root/"pilot/view-0"/name) for name in PLANES}


def activity(report, pilot, sync):
    safe_gpu(report, sync)
    b = report["benchmark"]
    ticks = 300 if sync else 2100
    check(report["device"] == "NVIDIA GeForce RTX 4070 Ti" and report["quality"] == "native" and
          (report["render_width"], report["render_height"], report["samples"]) == (1920, 1080, 1) and
          b["binary"] == pilot["hashes"]["binary"] and report["exit_code"] == 0 and
          b["camera_from"] == b["camera_to"] == pilot["camera_pose"], "Wrong launch, build or camera")
    check(all(report[key] for key in ("taa", "gi", "pcss", "contact_shadows", "fog", "clouds", "bloom",
                                       "auto_exposure", "horizon", "wind", "water", "draw_bridges")) and
          report["shadow_cascades"] == 3 and b["hiz"] and b["spray_light"] and
          b["fog_froxels"] > 0 and b["bloom_levels"] > 1 and b["exposure_samples"] > 0 and
          0 < b["exposure"] < float("inf") and min(b["gi_pixels"]) > 0 and report["taa_frames"] == ticks,
          "Inactive lighting, Hi-Z or temporal reconstruction")
    check(b["particles"] == 250000 and b["active_bands"] >= 1000 and b["active_spray"] > 0 and
          b["changed_spray_pixels"] > 0 and b["foam_cells"] > 100 and b["foam_pixels"] > 0 and
          min(b["water_pixels"]) > 0 and b["last_particle_tick"] == ticks, "Missing river activity")
    check(b["probe_ticks"] == [1, 300] and b["warmup"] == 300 and b["frames"] == ticks-300 and
          min(b["robot_pixels"]) > 100 and b["changed_robot_pixels"] > 200 and b["displacement_m"] >= .2 and
          len(b["bridge"]["plank_pixels"]) == 6 and b["grass_last"]["valid"] >= 100000 and
          b["grass_last"]["deflected_1cm"] >= .9*b["grass_last"]["untouched"] > 0,
          "Missing bank motion, grass or deck")
    heap = b["heap"]
    check(heap["frames"] == ticks-2 and heap["setup_calls"] > 0 and heap["steady_calls"] == 0 and
          report["budget_checks"] >= ticks and b["min_headroom_bytes"] >= 2**30,
          "Incomplete allocation probe or memory budget exceeded")


def controls(root):
    hazard = load(root/"hazard.json")
    check(hazard["code"] == "SYNC_HAZARD" and hazard["exit_code"] == 3 and hazard["validate_sync"] and
          hazard["sync_errors"] == hazard["validation_errors"] == 1 and
          hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE", "Missing sync negative control")
    pilot = load(root/"pilot/report.json")
    safe_gpu(pilot)
    check(pilot_hashes(root) == load(root/"pilot-sha256.json") and len(pilot["views"]) == 3,
          "Stale or incomplete pilot")
    for name in TARGETS:
        check(load(root/f"{name}.json")["status"] == "PASS", f"Failed preflight for {name}")
    activity(load(root/"sync.json"), pilot, True)
    return pilot


def collect(proof):
    root = proof.out
    save(root/"hazard.json", proof.run(TOOL, "--headless", "--test-sync-hazard", expected=3, code="SYNC_HAZARD"))
    proof.run(TOOL, *ROUTE, "--quality", "native", "--validate", "--out", root/"pilot", timeout=60)
    for name, (identifier, minimum) in TARGETS.items():
        preflight(proof, name, root/"pilot", "--view", 0, "--require-id", identifier, "--min-pixels", minimum)
    save(root/"pilot-sha256.json", pilot_hashes(root))
    save(root/"sync.json", proof.run(TOOL, *ROUTE, "--benchmark", "--validate", timeout=100))
    controls(root)
    for i in range(1, 4):
        save(root/f"launch-{i}.json", proof.run(TOOL, *ROUTE, "--benchmark", timeout=100))


def measure(root):
    pilot = controls(root)
    rows, seen = [], set()
    for i in range(1, 4):
        report = load(root/f"launch-{i}.json")
        activity(report, pilot, False)
        b = report["benchmark"]
        trace = tuple(b["gpu_ms"])
        check(trace not in seen, "Duplicate timestamp trace")
        seen.add(trace)
        check(b["moving_frames"] == len(b["meshlets"]) == len(b["sph_force_ms"]) == 1800 and
              min(b["sph_force_ms"]) > 0 and min(m["triangles"] for m in b["meshlets"]) > 0 and
              min(b["grass_instances"]) > 0, "Inactive actor, SPH, grass or meshlet draw")
        p = b["passes_ms"]
        # The single-sample TAA path has no MSAA resolve. Its two adjacent
        # timestamps can be equal. Still reconcile all measured intervals.
        stages = b["scene_intervals_ms"]
        for label, first, last in (("water", "snapshot", "surface"), ("scene", "opaque", "resolve")):
            pair = np.asarray([stages[first], stages[last]])
            check(pair.shape == (2, 1800) and np.isfinite(pair).all() and pair[0].min() > 0 and
                  (pair[1].min() >= 0 if last == "resolve" else pair[1].min() > 0) and
                  np.allclose(pair.sum(0), p[label], rtol=0, atol=1e-8), f"Invalid {label} stages")
        fog = partition(trace, [*p.values(), b["gi_ms"], b["contact_ms"]], b["fog_ms"], True)
        check(np.array_equal(np.add(p["gtao"], p["composite"]), b["post_ms"]) and
              np.all(np.asarray(b["sph_force_ms"]) <= b["field_upload_ms"]) and
              np.all(np.asarray(b["field_upload_ms"]) <= p["cull"]), "Invalid nested GPU timestamps")
        for key in ("gpu", "frame", "sim", "prepare"):
            samples = b[f"{key}_ms"]
            rank = 99 if key == "frame" else 95
            check(len(samples) == 1800 and np.isfinite(samples).all() and min(samples) > 0 and
                  sorted(samples)[18*rank-1] == b[f"{key}_p{rank}_ms"], f"Wrong {key} timing rank")
        check(0 < b["fps"] <= 1.01*1800000/sum(b["frame_ms"]), "Inconsistent throughput")
        spikes = sum(t > 33.33 for t in b["frame_ms"])
        passed = (b["fps"] >= 100 and p95(trace) <= 8 and b["frame_p99_ms"] <= 16.67 and
                  max(b["sim_p95_ms"], b["prepare_p95_ms"]) <= 3 and spikes <= 1)
        rows.append(dict(fps=b["fps"], gpu_ms=p95(trace), frame_ms=b["frame_p99_ms"], over_33_ms=spikes,
                         sim_ms=b["sim_p95_ms"], prepare_ms=b["prepare_p95_ms"], fog_ms=fog,
                         gi_ms=p95(b["gi_ms"]), shadow_contact_ms=p95(np.add(b["contact_ms"], p["shadows"])),
                         post_p50_ms=post_median(b["post_ms"]), post_ms=p95(b["post_ms"]),
                         water_ms=b["water_p95_ms"], grass_ms=b["grass_p95_ms"], scene_ms=p95(p["scene"]),
                         opaque_ms=p95(stages["opaque"]), peak_bytes=report["vram_peak_bytes"],
                         headroom=b["min_headroom_bytes"], heap=b["heap"]["steady_calls"], passed=passed))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--out", type=Path)
    mode.add_argument("--check", type=Path)
    args = parser.parse_args()
    if args.out:
        if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
            parser.error("Choose a fresh output directory under runs/")
        audit_native_tests(args.out)
        proof = Bench(args.out, Path("build/release/bin"))
        try:
            collect(proof)
        finally:
            proof.finish()
    rows = measure(args.out or args.check)
    if args.out:
        save(args.out/"summary.json", rows)
    else:
        audit = load(args.check/"desktop.json")
        check(audit["sources"] and audit["during_samples"] and audit["new_wind_windows"] == 0 and
              audit["backend"] == "native" and audit["launcher_exit"] in (0, 4), "Missing host audit")
        check(rows == load(args.check/"summary.json"), "Stale summary")
    print(json.dumps(rows, indent=2, allow_nan=False))
    if not all(row["passed"] for row in rows):
        raise SystemExit(4)


if __name__ == "__main__":
    main()
