#!/usr/bin/env python3
"""Read back a full WIND-6 proof from a directory or a frozen bundle. No GPU or display."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess as sp
import sys

import numpy as np

from bench_capture import p95
from editor_layout import inspect_layout, verify_traces
from editor_window import AREA, changed, check, decoded, revision, safe_gpu, sha
from grass_bench import budgets
from grass_evidence import audit_roots, clip, cpu_replay, front, read, tracks, wind_pair
from verify_grass import same_scene


def load(path):
    return json.loads(path.read_text())


def feedback(root, result):
    where = root/"feedback"
    previous, current = (read(where/name) for name in ("before", "after"))
    before, after = (decoded(where/name/"view-0/rgb.png") for name in ("before", "after"))
    for data in (previous, current):
        safe_gpu(data)
        check(data["motion_tick"] == data["tick"] == 0, "Edit moved the clock")
    for name, image in (("before", before), ("after", after)):
        check(np.array_equal(decoded(where/f"window-{name}.png")[AREA], image[AREA]),
              "Window and PNG disagree")
    check(result == load(where/"latency.json") and tuple(result["before"]) == revision(previous) and
          tuple(result["after"]) == revision(current) == revision(load(where/"accepted.json")) and
          current["revision"] == previous["revision"]+1 and changed(before, after) == result["pixels"] > 5000,
          "Edit or revision mismatch")
    start, window, png = result["monotonic_ns"]
    check(0 < (window-start)/1e6 == result["e2e_change_to_window_ms"] <= 250 and
          window < png and (png-start)/1e6 == result["e2e_change_to_png_ms"] < 2000, "Edit timing mismatch")
    events = [json.loads(row) for row in (where/"native/events.jsonl").read_text().splitlines()]
    check(result["stale_rejected"] and any(e["action"] == "reject" and
          e["code"] == "REVISION_CONFLICT" for e in events), "Missing stale revision negative")


def verify_bench(root, report):
    runs = []
    for i in range(4):
        for letter in ("A", "B"):
            name = f"{i}-{letter}"
            result = budgets(load(root/f"gameplay/{name}.json"), i == 0, letter == "A")
            if result:
                runs.append(dict(name=name, **result))
    check(runs == report["gameplay"] == load(root/"gameplay/summary.json"), "Stale GPU summary")
    for series, summary, limit in (("cold", report["cold_p95_ms"], 2000),
                                   ("warm", report["warm"]["p95_ms"], 250)):
        gate = load(root/series/"results.json")
        key = "ms" if series == "warm" else "wall_ms"
        rows = gate["samples"]
        check(len(rows) == 30 and p95([s[key] for s in rows]) == gate["p95_ms"] == summary <= limit,
              f"{series} summary mismatch")
        if series == "cold":
            for tick, sample in enumerate(rows, 81):
                frame = root/f"cold/frame-{tick}"
                state = read(frame)
                safe_gpu(state, False)
                check(sample["tick"] == tick == state["motion_tick"] and
                      sha(frame/"report.json") == sample["report_sha256"], "Stale cold launch")
        else:
            medians = [np.median([s["bytes"] for s in rows[i:i+5]]) for i in range(0, 30, 5)]
            check(medians == gate["median_bytes"] and all(s["pixels"] > 5000 for s in rows) and
                  max(medians)-min(medians) == gate["drift_bytes"] == report["warm"]["drift_bytes"] <= 64*1024**2,
                  "Edit set or memory mismatch")


def verify(root, binaries=None, desktop=False):
    report = load(root/"grass.json")
    check(report["status"] == "PASS" and not report["preflight_only"], "Incomplete live run")
    log = load(root/"commands.json")
    verify_traces(root, log["commands"])
    clients = [e for e in log["commands"] if Path(e["command"][0]).name == "wind_editor"]
    check(clients and all(e["exit"] == 0 and {"--headless", "--script"} <= set(e["command"])
                          for e in clients), "Expected native editor sessions")
    if desktop or (root/"desktop.json").exists():
        audit = load(root/"desktop.json")
        check(audit["backend"] == "native" and audit["new_wind_windows"] == audit["launcher_exit"] == 0 and
              all(n == 0 for source in audit["wind_engine_windows"].values() for n in source.values()),
              "Host client detected")
        if desktop:
            check(audit["during_samples"] and set(audit["nonempty_client_lists"]) == {"X11", "KWin/Wayland"},
                  "Missing desktop observer")
    hashes = log["binary_sha256"]
    check(set(hashes) == {"wind_editor", "rendercheck", "worldctl", "ball_tests",
                          "rendercheck_allocations", "grass_field_tests"} and
          hashes["rendercheck_allocations"] == report["allocations"]["binary_sha256"], "Incomplete binary list")
    if binaries:
        check(all(sha(binaries/tool) == digest for tool, digest in hashes.items()), "Mismatched binary")
    modules = report["shaders"]
    check(set(modules) == {"grassVertex", "grassPixel", "grassShadow", "grassCull", "grassCompact"},
          "Missing grass shaders")
    for entry, hashes in modules.items():
        path = root/"spirv"/(entry+".spv")
        layout = load(path.with_suffix(".json"))
        raw = json.dumps(layout, sort_keys=True, separators=(",", ":")).encode()
        check(sha(path) == hashes["spirv_sha256"] and hashlib.sha256(raw).hexdigest() == hashes["layout_sha256"],
              "Incorrect shader or layout")
    if binaries:
        for name in ("wind_editor", "rendercheck", "rendercheck_allocations"):
            code = (binaries/name).read_bytes()
            check(all((root/"spirv"/(entry+".spv")).read_bytes() in code for entry in modules),
                  "Stale embedded shader")
    for flag in ("--no-wind", "--no-tracks"):
        off = load(root/(flag[2:]+".json"))
        safe_gpu(off)
        check(off["code"] == "INACTIVE_MOTION" and off["exit_code"] == 3 and
              off["grass"] == report["disabled"][flag] and
              (off["grass"]["deflected_1cm"] == 0) == (flag == "--no-wind") and
              (off["grass"]["pressed"] == 0) == (flag == "--no-tracks"), "Wrong disabled control")
    heap = load(root/"allocations.json")
    safe_gpu(heap)
    receipt = heap["benchmark"]["heap"]
    check(receipt["frames"] == 598 and receipt["setup_calls"] > 0 and receipt["steady_calls"] == 0 and
          all(report["allocations"][k] == v for k, v in receipt.items()), "Incomplete allocation check")
    for mode in ("direct", "compute"):
        folder = root/mode
        data = read(folder)
        safe_gpu(data)
        for i, entry in enumerate(data["views"]):
            frame = folder/f"view-{i}"
            counts = audit_roots(frame, entry, wind=True, direct=mode == "direct")
            check(counts == report["direct_and_indirect"][i] and counts["valid"] >= 100000,
                  "Stale direct or compute evidence")
            if mode == "direct":
                other = root/f"compute/view-{i}"
                check(all(sha(f) == sha(other/f.name) for f in frame.iterdir()), "Different direct draw")
    sky, overview = root/"boundary/empty", root/"boundary/far"
    empty = audit_roots(sky, read(sky), minimum=0, wind=False)
    full = audit_roots(overview, read(overview), wind=False)
    check(empty["drawn"] == empty["sampled"] == full["detail"] == 0 and
          full["drawn"] == full["valid"] >= 100000 and report["boundary"] == dict(empty=empty, far=full),
          "Broken zero or full list")
    same_scene(root/"boundary/original", root/"boundary/again")
    for where, key in (("film", "layout"), ("hud", "hud"), ("edits", None)):
        layout = inspect_layout(root/where/"layout.json")
        check(layout == (report[key] if key else report["edits"]["layout"]) and layout["clipped"] == 0,
              "Layout mismatch")
    for name in report["edits"]["matching_rgb"]:
        check(sha(root/"edits"/name/"rgb.png") == sha(root/"rgb"/name/"rgb.png"), "Readback changed RGB")
    same_scene(root/"edits/pathRedo", root/"edits/stopped")
    same_scene(root/"film/opening", root/"film/reset")
    check(wind_pair(root/"wind/close", root/"calm/close") == report["close"] and
          wind_pair(root/"film/near", root/"near-calm/wide") == report["near"] and
          report["near"]["sampled"] >= 25000 and
          min(report["near"]["maximum_drop_mm"], report["close"]["maximum_drop_mm"]) > 50 and
          front([root/"wave"/name for name in ("west", "middle", "east")]) == report["front"],
          "Wind measurements disagree")
    check(tracks(root/"tracks", root/"unmarked") == report["tracks"], "Trail depths disagree")
    check(cpu_replay(root/"film", report["tracks"], (root/"playback.log").read_text()) == report["cpu_replay"],
          "Stale CPU replay or upload")
    for key, a, b in (("first", "unmarked/first", "tracks/first"),
                      ("second", "unmarked/second", "tracks/second"),
                      ("deeper", "tracks/first", "tracks/second"),
                      ("wind", "calm/close", "wind/close"),
                      ("transmission", "wind/light", "opaque/light")):
        folder = root/"diff"/key
        pair = [root/name/"scene.png" for name in (a, b)]
        delta = read(folder)
        actual = np.count_nonzero(np.any(decoded(pair[0]) != decoded(pair[1]), axis=2))
        value = report["light"]["pixels"] if key == "transmission" else report[key+"_pixels"]
        check(delta["input_sha256"] == list(map(sha, pair)) and delta["code"] == "DIFFERENCE" and
              actual == delta["changed_pixels"] == value > 1000 and
              sha(folder/"heatmap.png") == delta["files_sha256"]["heatmap.png"], f"Wrong {key} pair")
    check(clip(root/"film", report["layout"]["frames"], []) == report["video"], "Stale decoded clip")
    feedback(root, report["feedback"])
    if report["benchmark"]:
        verify_bench(root, report)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--bin", type=Path, help="compare binaries with the recorded SHA-256 digests")
    parser.add_argument("--desktop", action="store_true", help="require both active desktop observers")
    args = parser.parse_args()
    try:
        verify(args.folder, args.bin, args.desktop)
        print("PASS", args.folder/"grass.json")
    except (OSError, ValueError, RuntimeError, TypeError, KeyError, IndexError, sp.SubprocessError) as error:
        sys.exit(str(error))
