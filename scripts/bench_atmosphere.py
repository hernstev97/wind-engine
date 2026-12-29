#!/usr/bin/env python3
"""WIND-29: validate, then time nine serial native 1080p launches. Recheck offline with --check."""
import argparse
import json
from pathlib import Path
import subprocess

import numpy as np

from bench_capture import p95
from check_rapids import performance, read
from check_water_evidence import intervals
from editor_window import Proof, check, safe_gpu, save, sha
from grass_bench import FILM, PLAY, SCENE, budgets
from headless_window import audit_native_tests
from post_budget import post_median
from verify_headless import preflight

TOOL = "rendercheck_allocations"
SCENES = ("full", "rapids", "meadow")
ROUTE = ("--inputs", PLAY, "--views", FILM, "--tick", 0, "--grass")


class Bench(Proof):
    def binaries(self):
        return {name: sha(self.bin/name) for name in (TOOL, "worldctl")}

    def launch(self, name, scene, sync):
        print("Starting", name, flush=True)
        if scene == "rapids":
            cmd = [str(self.bin/TOOL), "rapids", "--headless", "benchmark-sync" if sync else "benchmark",
                   str(self.out/name)]
            result = subprocess.run(cmd, env=self.env, timeout=100)
            self.events.append(dict(command=cmd, exit=result.returncode))
            if result.returncode:
                raise SystemExit(result.returncode)
        else:
            world = self.out/"full.json" if scene == "full" else SCENE
            data = self.run(TOOL, "capture", world, "--benchmark", *ROUTE,
                            *(["--validate"] if sync else []), timeout=100)
            (self.out/name).mkdir()
            save(self.out/name/"report.json", data)


def controls(root):
    hazard = json.loads((root/"hazard.json").read_text())
    check(hazard["code"] == "SYNC_HAZARD" and hazard["exit_code"] == 3 and hazard["validate_sync"] and
          hazard["sync_errors"] == hazard["validation_errors"] == 1 and
          hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE", "Sync probe missed WAW")
    pilot = read(root/"pilot")
    safe_gpu(pilot)
    for key in ("ball", "boulder"):
        check(json.loads((root/f"{key}.json").read_text())["status"] == "PASS", "Preflight failed")
    binary = pilot["hashes"]["binary"]
    for scene in SCENES:
        activity(read(root/("sync-"+scene)), scene, binary, True)
    return binary


def activity(report, scene, binary, sync):
    data = report if scene == "rapids" else report["benchmark"]
    check(data["binary"] == binary and report["device"] == "NVIDIA GeForce RTX 4070 Ti" and
          all(report[k] for k in ("gi", "fog", "clouds", "bloom", "auto_exposure")) and
          data["fog_froxels"] > 0 and data["bloom_levels"] > 1 and data["exposure_samples"] > 0 and
          0 < data["exposure"] < float("inf"), "Wrong build, device or inactive optics")
    if scene == "rapids":
        check(report["validation"] == sync and report["errors"] == report["warnings"] == report["sync"] == 0
              and report["budget_checks"] >= report["frames"] and 0 < report["peak_bytes"] <= 4*2**30 and
              report["width"] == 1920 and report["height"] == 1080 and report["samples"] == 1 and
              report["active_bands"] > 1000 and report["active_spray"] > 0 and report["active_foam"] > 100 and
              report["taa_frames"] == report["frames"]-1 >= 119, "Invalid rapids or validation run")
        check(report["spray_light"] and report["horizon"] and report["contact_shadows"],
              "Missing spray light, horizon or river contacts")
        if sync:
            check(report["mode"] == "benchmark-sync" and report["changed_spray_pixels"] > 100,
                  "Missing rapids sync validation or spray motion")
        return
    heap = data["heap"]
    check(report["taa"] and report["taa_frames"] == (600 if sync else 2097) and
          report["shadow_cascades"] == 3 and report["pcss"] and report["contact_shadows"] and
          report["scan"] == ("shore-rock" in report["object_ids"]) == (scene == "full") and
          min(data["water_pixels"]) > 30000 and heap["setup_calls"] > 0 and heap["steady_calls"] == 0 and
          heap["frames"] == (598 if sync else 2098), "Inactive scene or steady allocations")
    budgets(report, sync, True)


def collect(proof):
    root = proof.out
    world = root/"full.json"
    proof.run("worldctl", "apply", SCENE, "examples/gi/boulder.json", "--out", world)
    save(root/"hazard.json", proof.run(TOOL, "--test-sync-hazard", expected=3, code="SYNC_HAZARD"))
    pilot = proof.run(TOOL, "capture", world, *ROUTE, "--validate", "--quality", "native",
                      "--out", root/"pilot", timeout=30)
    for name, key in (("ball", pilot["ball_id"]), ("boulder", pilot["object_ids"]["shore-rock"])):
        preflight(proof, name, root/"pilot", "--view", 0, "--require-id", key, "--min-pixels", 500)
    for scene in SCENES:
        proof.launch("sync-"+scene, scene, True)
    controls(root)
    # Keep every sample, even after a slow launch. A failed process (including
    # the VRAM guard) stops collection immediately.
    for i in range(1, 4):
        for scene in SCENES:
            proof.launch(f"{scene}-{i}", scene, False)


def measure(root):
    binary = controls(root)
    rows = {}
    seen = set()
    for i in range(1, 4):
        for scene in SCENES:
            name = f"{scene}-{i}"
            report = read(root/name)
            data = report if scene == "rapids" else report["benchmark"]
            trace = tuple(row[1] for row in data["timings_ms"]) if scene == "rapids" else tuple(data["gpu_ms"])
            check(trace not in seen, "Duplicate GPU trace")
            seen.add(trace)
            if scene == "rapids":
                row = performance(root/name)
            else:
                passes = data["passes_ms"]
                row = dict(fps=data["fps"], gpu_ms=p95(trace), frame_ms=data["frame_p99_ms"],
                           water_ms=data["water_p95_ms"], grass_ms=data["grass_p95_ms"],
                           scene_ms=p95(passes["scene"]), opaque_ms=intervals(data)["stages_p95_ms"]["opaque"],
                           shadows_ms=p95(passes["shadows"]), gi_ms=p95(data["gi_ms"]), fog_ms=p95(data["fog_ms"]),
                           shadow_contact_ms=p95(np.add(data["contact_ms"], passes["shadows"])),
                           post_p50_ms=post_median(data["post_ms"]), post_ms=p95(data["post_ms"]),
                           peak_bytes=report["vram_peak_bytes"], headroom=data["min_headroom_bytes"],
                           heap=data["heap"]["steady_calls"], passed=True)
            try:
                activity(report, scene, binary, False)
            except (RuntimeError, ValueError) as error:
                row.update(passed=False, failure=str(error))
            rows[name] = row
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--out", type=Path, help="new directory under runs/")
    mode.add_argument("--check", type=Path, help="recompute an existing launch set offline")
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
        audit = json.loads((args.check/"desktop.json").read_text())
        check(audit["sources"] and audit["during_samples"] and audit["new_wind_windows"] == 0 and
              audit["backend"] == "native" and audit["launcher_exit"] in (0, 4), "Missing host audit")
        check(rows == json.loads((args.check/"summary.json").read_text()), "Stale launch results")
    print(json.dumps(rows, indent=2, allow_nan=False))
    if not all(row["passed"] for row in rows.values()):
        raise SystemExit(4)


if __name__ == "__main__":
    main()
