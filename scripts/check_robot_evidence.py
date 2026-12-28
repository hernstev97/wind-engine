#!/usr/bin/env python3
"""Check a full unit-07 run offline, including its recorded editor frames and measurement series."""

import argparse
import json
from pathlib import Path
import statistics
import subprocess as sp
import sys

import numpy as np

from acceptance_bundle import NEGATIVES
from bench_capture import p95
from editor_window import AREA, changed, check, decoded, revision, safe_gpu, sha
from grass_evidence import read
from robot_bench import timings
from robot_editor import compare_repro, movie, recorded_trail, verify_controls
from robot_evidence import SPEC, contact, gait, lighting, load, look, reflection, resets, rig
from water_editor import rows


def desktop(audit):
    sources = {"X11", "KWin/Wayland"}
    check(audit["backend"] == "native" and audit["during_samples"] > 0 and
          audit["new_wind_windows"] == audit["launcher_exit"] == 0 and
          set(audit["sources"]) == set(audit["nonempty_client_lists"]) ==
          set(audit["wind_engine_windows"]) == sources and
          all(count == dict(before=0, during_max=0, after=0)
              for count in audit["wind_engine_windows"].values()), "Host window or missing observation")


def import_rejections(entries):
    probes = [e for e in entries if e.get("rejection") == "ASSET_HASH"]
    check(len(probes) == 2 and all(e["exit"] == 2 and len(e["command"]) == 3 and
          Path(e["command"][0]).name == "robot_import" and
          all(not Path(arg).is_absolute() for arg in e["command"]) for e in probes),
          "Expected two portable import rejections")
    first, second = (list(map(Path, e["command"])) for e in probes)
    check(first[:2] == second[:2] and first[2] == first[1]/"rig.json" and second[2] == SPEC,
          "Expected separate rig and GLB corruptions")


def commands(root, binaries):
    log = load(root/"commands.json")
    names = {"robot_import", "robot_tests", "rendercheck_allocations", "wind_editor",
             "rendercheck", "worldctl", "ball_tests"}
    check(log["binary_sha256"] == {name: sha(binaries/name) for name in names}, "Stale binaries")
    editors = [row["command"] for row in log["commands"] if Path(row["command"][0]).name == "wind_editor"]
    check(len(editors) >= 12 and all("--headless" in cmd and "--script" in cmd for cmd in editors),
          "Missing native scripts")
    for code, expected in (("WIDGET_MISSING", 3), ("INVALID_SCRIPT", 2)):
        check(any(e.get("code") == code and e["exit"] == expected and e["command"] in editors
                  for e in log["commands"]), f"Missing editor rejection {code}")
    for code, expected in {**NEGATIVES, "ROBOT_STOPPED": 3}.items():
        folder = root/"negative"
        row = load(folder/(code+".json"))
        check(row["exit_code"] == expected and row["code"] ==
              ("INACTIVE_MOTION" if code == "ROBOT_STOPPED" else code) and
              (folder/(code+".stderr.txt")).stat().st_size, f"Missing negative {code}")
    import_rejections(log["commands"])
    check(any(e.get("code") == "REVISION_CONFLICT" and e["exit"] == 2 for e in log["commands"]),
          "Missing stale revision rejection")
    for name in ("pilot-gate", "pilot-layout", "film-layout", "reset-layout", "gait-layout", "switch-layout",
                 "portrait-layout", "three-views", "front-gate", "side-gate", "three-quarter-gate",
                 "hidden-negative", "still-negative"):
        gate = load(root/(name+".json"))
        check(gate["exit_code"] == (3 if name.endswith("-negative") else 0), f"Invalid {name}")
    for name in ("film", "unmarked", "cycles", "gait", "look-left", "look-right", "portrait", "switch",
                 "panel-switch", "refocus", "tuned", "standard"):
        report = read(root/name)
        safe_gpu(report)
        check(report["render_target"] == "offscreen" and report["clipped"] == report["exit_code"] == 0,
              f"Missing editor frame or clipped layout in {name}")
    return log["commands"]


def feedback(root):
    data = load(root/"latency.json")
    frames = []
    for side in ("before", "after"):
        report = read(root/side)
        safe_gpu(report)
        window = decoded(root/("window-"+side+".png"))
        frame = decoded(root/side/"view-0/rgb.png")
        check(np.array_equal(window[AREA], frame[AREA]) and report["motion_tick"] == data["tick"] == 0
              and list(revision(report)) == data[side], f"Stale {side} capture")
        frames.append(frame)
    before, after = data["before"], data["after"]
    check(after[0] == before[0]+1 and after[1] != before[1] and
          all(list(revision(load(root/f))) == after for f in ("accepted.json", "cli-revision.json"))
          and changed(*frames) == data["pixels"] > 20000, "Edit did not reach both outputs")
    start, seen, decoded_ns = data["monotonic_ns"]
    check(0 < (seen-start)/1e6 == data["e2e_change_to_window_ms"] <= 250 and
          (seen-start)/1e6 < (decoded_ns-start)/1e6 == data["e2e_change_to_png_ms"] < 2000 and
          data["stale_rejected"] and 0 < data["gpu_busy_ms"] < 2000, "Invalid feedback timings")
    return data


def series(folder, key, limit):
    report = load(folder/"results.json")
    values = [row[key] for row in report["samples"]]
    check(len(values) == 30 and np.isfinite(values).all() and min(values) > 0 and
          p95(values) == report["p95_ms"] <= limit, f"Timing failure in {folder.name}")
    return report


def check_edits(samples, initial, applied):
    # The operation ID is part of the world hash. Each placement is new,
    # while every undo restores the exact hash measured before the series.
    check(len(applied) == len(samples) == 30 and len({r["revision"][1] for r in samples[::2]}) == 15 and
          all(event["code"] == "OK" and event["op_id"] == f"spawn-{i}" and
              event["ipc_changes"] == i+1 and list(revision(event)) == sample["revision"] and
              sample["revision"][0] == initial[0]+i+1 and
              (sample["revision"][1] == initial[1]) == (i % 2 == 1) and
              sample["kind"] == ("undo" if i % 2 else "place") and sample["pixels"] > 20000
              for i, (event, sample) in enumerate(zip(applied, samples))), "Stale edit history")


def process_times(root, log):
    warm = series(root/"warm", "ms", 250)
    samples = warm["samples"]
    medians = [statistics.median(s["bytes"] for s in samples[i:i+5]) for i in range(0, 30, 5)]
    check_edits(samples, revision(load(root/"warm/window-before.json")),
                [e for e in rows(root/"warm/native") if e["event"] == "ipc"])

    check(medians == warm["median_bytes"] and min(medians) > 0 and
          max(medians)-min(medians) == warm["drift_bytes"] <= 64*1024**2 and
          not all(x < y for x, y in zip(medians, medians[1:])), "VRAM drift")
    cold = series(root/"cold", "wall_ms", 2000)
    control = read(root/"cold/validation")
    safe_gpu(control)
    check(read(root/"cold/warmup")["hashes"] == control["hashes"], "Unmatched sync validation")
    times = {Path(e["command"][-1]).name: e["ms"] for e in log if "ms" in e and
             Path(e["command"][0]).name == "rendercheck" and e["exit"] == 0}
    revisions = set()
    for tick, sample in enumerate(cold["samples"], 381):
        folder = root/"cold"/f"frame-{tick}"
        row = read(folder)
        safe_gpu(row, False)
        check(sha(folder/"report.json") == sample["report_sha256"] and row["world_hash"] not in revisions
              and row["motion_tick"] == row["robot"]["tick"] == sample["tick"] == tick
              and list(revision(row)) == sample["revision"] and row["motion_sample_ticks"] == 30
              and row["displacement_m"] > .8 and row["changed_moving_pixels"] > 500 and
              row["hashes"]["binary"] == control["hashes"]["binary"] and
              times[folder.name] == sample["wall_ms"], "Invalid moving cold capture")
        revisions.add(row["world_hash"])
    return dict(p95_ms=warm["p95_ms"], drift_bytes=warm["drift_bytes"]), cold["p95_ms"]


def verify(root, binaries, source, *, audit=True):
    data = load(root/"robot.json")
    check(data["schema"] == 1 and data["status"] == "PASS" and data["mode"] == "full",
          "Need a completed full run")
    if audit:
        desktop(load(root/"desktop.json"))
    log = commands(root, binaries)
    replay = load(root/"replay.json")
    check(replay["ticks"] == read(root/"film/gaze")["robot_inputs"]["ticks"], "Wrong editor tape")
    measured = dict(controls=verify_controls(root), rig=rig(source, load(root/"import.json")),
                    repro=compare_repro(root, log),
                    contacts=contact(load(root/"contacts.json"), replay),
                    material=lighting(root), reflection=reflection(root),
                    trail=recorded_trail(root, replay),
                    look=look(root/"look-left", root/"look-right"), gait=gait(root/"gait"),
                    reset=resets(root/"cycles"), feedback=feedback(root/"feedback"),
                    gameplay=timings(root/"gameplay"), movie=movie(root, source))
    measured["warm"], measured["capture_p95_ms"] = process_times(root, log)
    for key, value in measured.items():
        check(value == data[key], f"Inconsistent {key}")
    return measured


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("proof", type=Path)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--source", type=Path, default=Path("."))
    args = parser.parse_args()
    measured = verify(args.proof, args.bin, args.source)
    print(json.dumps(dict(status="PASS", **measured), indent=2, allow_nan=False))


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, TypeError, OSError, KeyError, sp.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
