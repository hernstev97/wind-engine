#!/usr/bin/env python3
"""WIND-19 underwater lake. One sync launch, three timed launches, offline replay."""
import argparse
import json
from pathlib import Path

import numpy as np

from bench_atmosphere import Bench, PLAY, TOOL
from bench_capture import p95
from bench_editor import verify_gameplay
from check_rapids import plane, read
from check_water_evidence import intervals, load
from editor_window import check, safe_gpu, save, sha
from headless_window import audit_native_tests
from post_budget import post_median
from verify_headless import preflight

LAKE = Path("examples/water/underwater.json")
# A 0.5 m radius sphere displaces 523.6 kg of fresh water. Keep it slightly
# heavier so gravity and drag move it through the water for the entire lap.
MASS_KG = 537
ROUTE = ("capture", LAKE, "--inputs", PLAY, "--views", LAKE.with_name("underwater-views.json"),
         "--tick", 0, "--ball-mass-kg", MASS_KG)


def planes(root):
    return {name: sha(root/"pilot/view-0"/name) for name in ("id.u32.bin", "water-optics.u32.bin")}


def controls(root):
    hazard = load(root/"hazard.json")
    check(hazard["code"] == "SYNC_HAZARD" and hazard["exit_code"] == 3 and hazard["validate_sync"] and
          hazard["sync_errors"] == hazard["validation_errors"] == 1 and
          hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE", "Sync probe missed WAW")
    pilot = read(root/"pilot")
    safe_gpu(pilot)
    for key in ("ball", "boulder", "water"):
        check(load(root/f"{key}.json")["status"] == "PASS", f"Preflight failed: {key}")
    view = pilot["views"][0]
    check(planes(root) == load(root/"pilot-sha256.json"), "Stale pilot readback")
    ids = plane(root/"pilot")
    optics = plane(root/"pilot", "water-optics")
    underside = (ids == 2) & ((optics & (1 << 26)) != 0)
    air = (optics & (1 << 27)) != 0
    mirror = (optics & (1 << 31)) != 0
    full = ((optics >> 8) & 255) == 255
    counts = dict(underside_pixels=int(underside.sum()), transmitted_pixels=int((underside & air).sum()),
                  tir_hit_pixels=int((underside & ~air & full & mirror).sum()))
    check(counts["underside_pixels"] > 300000 and min(counts.values()) > 10000 and
          view["gi_pixels"] > 0 and view["camera_pose"] == pilot["camera_pose"],
          f"Inactive underwater view: {counts}")
    return pilot, counts


def activity(report, pilot, sync):
    b = report["benchmark"]
    heap = b["heap"]
    eye = report["camera_pose"]["eye_m"][2]
    start, end = b["probe_ball_z_m"]
    a, z = b["probe_water_level_m"]
    check(report["device"] == "NVIDIA GeForce RTX 4070 Ti" and report["exit_code"] == 0 and
          b["binary"] == pilot["hashes"]["binary"] and report["world_hash"] == pilot["world_hash"] and
          report["camera_pose"] == pilot["camera_pose"] and report["ball_mass_kg_override"] == MASS_KG and
          min(a, z) > max(eye + .2, start + .5, end + .5) and start - end > 1 and
          min(b["water_pixels"]) > 300000, "Wrong build, view or submerged trajectory")
    check(all(report[k] for k in ("playing", "scan", "sky", "wind", "refraction", "absorption", "caustics",
                                  "contact_waves", "pcss", "contact_shadows", "gi", "fog", "clouds",
                                  "bloom", "auto_exposure", "taa")) and report["shadow_cascades"] == 3 and
          report["taa_frames"] == (300 if sync else 2094) and b["fog_froxels"] > 0 and
          b["bloom_levels"] > 1 and b["exposure_samples"] > 0 and 0 < b["exposure"] < float("inf") and
          heap["setup_calls"] > 0 and heap["steady_calls"] == 0 and heap["frames"] == (298 if sync else 2098),
          "Inactive lighting, temporal history or allocation counter")
    verify_gameplay(report, sync, True)


def collect(proof):
    root = proof.out
    save(root/"hazard.json", proof.run(TOOL, "--test-sync-hazard", expected=3, code="SYNC_HAZARD"))
    pilot = proof.run(TOOL, *ROUTE, "--validate", "--water-probe", "--quality", "native",
                      "--out", root/"pilot", timeout=30)
    for name, key in (("ball", pilot["ball_id"]), ("boulder", pilot["object_ids"]["submerged"]), ("water", 2)):
        preflight(proof, name, root/"pilot", "--view", 0, "--require-id", key, "--min-pixels", 500)
    save(root/"pilot-sha256.json", planes(root))
    controls(root)
    sync = proof.run(TOOL, *ROUTE, "--benchmark", "--validate", timeout=100)
    save(root/"sync.json", sync)
    activity(sync, pilot, True)
    for i in range(1, 4):
        save(root/f"launch-{i}.json", proof.run(TOOL, *ROUTE, "--benchmark", timeout=100))


def measure(root):
    pilot, counts = controls(root)
    activity(load(root/"sync.json"), pilot, True)
    rows = []
    seen = set()
    for i in range(1, 4):
        report = load(root/f"launch-{i}.json")
        b = report["benchmark"]
        trace = tuple(b["gpu_ms"])
        check(trace not in seen, "Duplicate timestamp trace")
        seen.add(trace)
        p = b["passes_ms"]
        row = dict(fps=b["fps"], gpu_ms=p95(trace), frame_ms=b["frame_p99_ms"],
                   water_ms=b["water_p95_ms"], scene_ms=p95(p["scene"]),
                   opaque_ms=intervals(b)["stages_p95_ms"]["opaque"], gi_ms=p95(b["gi_ms"]),
                   shadow_contact_ms=p95(np.add(b["contact_ms"], p["shadows"])), fog_ms=p95(b["fog_ms"]),
                   post_p50_ms=post_median(b["post_ms"]), post_ms=p95(b["post_ms"]),
                   sim_ms=b["sim_p95_ms"], prepare_ms=b["prepare_p95_ms"], peak_bytes=report["vram_peak_bytes"],
                   headroom=b["min_headroom_bytes"], heap=b["heap"]["steady_calls"], passed=True)
        try:
            activity(report, pilot, False)
            check(0 < p95(p["cull"]) <= .6 and 0 < p95(p["shadows"]) <= 1.1 and
                  max(row["opaque_ms"], row["scene_ms"]) <= 1.8 and row["water_ms"] <= 1 and
                  min(p["reflection"]) > 0, "Pass budget exceeded or disabled mirror")
        except (RuntimeError, ValueError) as error:
            row.update(passed=False, failure=str(error))
        rows.append(row)
    return dict(pilot=counts, launches=rows)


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
    result = measure(args.out or args.check)
    if args.out:
        save(args.out/"summary.json", result)
    else:
        audit = load(args.check/"desktop.json")
        check(audit["sources"] and audit["during_samples"] and audit["new_wind_windows"] == 0 and
              audit["backend"] == "native" and audit["launcher_exit"] in (0, 4), "Missing host audit")
        check(result == load(args.check/"summary.json"), "Stale launch results")
    print(json.dumps(result, indent=2, allow_nan=False))
    if not all(row["passed"] for row in result["launches"]):
        raise SystemExit(4)


if __name__ == "__main__":
    main()
