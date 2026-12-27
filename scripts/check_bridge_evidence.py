#!/usr/bin/env python3
"""Read back a full WIND-5 proof without starting an editor or opening the GPU."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess as sp
import sys

import numpy as np

from bench_capture import p95
from bench_editor import motion
from bridge_bench import AREA, gameplay_result
from bridge_pixels import VIEW, geometry
from bridge_window import EXAMPLE, decode_clip
from editor_layout import verify_traces
from editor_window import changed, check, decoded, revision, safe_gpu, sha


def read(path):
    return json.loads(path.read_text())


def verify_clip(root, summary):
    path = root/"window.mp4"
    receipt = read(root/"bridge-recording/receipt.json")
    stream = json.loads(sp.check_output([
        "ffprobe", "-v", "error", "-count_frames", "-select_streams", "v:0",
        "-show_streams", "-of", "json", path], timeout=30))["streams"][0]
    samples = receipt["samples"]
    tracking = read(root/"decoded.json")
    check(sha(path) == receipt["sha256"] == summary["mp4_sha256"] == tracking["sha256"] and
          (stream["width"], stream["height"], stream["codec_name"]) == (1280, 720, "h264") and
          stream["avg_frame_rate"] == "30/1" and int(stream["nb_read_frames"]) ==
          len(samples) == len(tracking["rows"]) == 300 and len({s["raw_sha256"] for s in samples}) > 120,
          "Missing, frozen or mismatching video")
    measured, detected = decode_clip(path, receipt)
    check(detected == summary == read(root/"clip.json") and measured["rows"] == tracking["rows"],
          "Recorded ball or plank motion differs from decoded frames")
    for i, sample in enumerate(samples):
        observed = (sum(sample["read_ns"])/2-receipt["start_ns"])/1e6
        check(abs(observed-i*1000/30) < 70, "Non-real-time samples")
    events = receipt["events"]
    states = {e["label"]: e["state"] for e in events}
    check(all(a["observed_ms"] < b["observed_ms"] for a, b in zip(events, events[1:]))
          and all(s["cursor"]["clipped"] == 0 for s in states.values()), "Timeline or clipping")
    placed = states["Setzen"]
    wet = states["Wasser"]["bridges"][0]["planks"]
    check(states["Wasserquerung"]["crossing_count"] == 1 and
          states["Wasserwarnung"]["cursor"]["result"] == "UNDERWATER" and
          states["Vorschau"]["cursor"]["result"] == "OK" and
          states["Play"]["playing"] and states["Last"]["bend_mm"] > 10 and
          not states["Last"]["fractures"] and states["Bruch"]["fractures"] == 1 and
          [i for i, beam in enumerate(wet) if beam["fracture_tick"]] == [0] and
          wet[0]["fracture_impulse_ns"] > 5 and wet[0]["position_m"][2] < -.70 and
          revision(placed) == revision(states["Stopp"]) and
          states["Strg+Z"]["world_hash"] == states["Wasserquerung"]["world_hash"] and
          not states["Strg+Z"]["bridges"], "Incomplete clip sequence")


def verify_edits(root, info):
    proof = read(root/"preflight.json")
    check(proof["elapsed_ms"] == info["preflight_ms"] <= 30000 and
          all(sha(EXAMPLE/file) == digest for file, digest in proof["source_sha256"].items()),
          "Wrong source or visibility budget")
    for name in ("before", "route", "after", "load", "fall", "water"):
        moving = "tick" in proof[name]
        where = root/"motion"/name if moving else root/name
        state = read(where/"report.json")
        safe_gpu(state)
        check(state["motion_tick"] == state["tick"] == proof[name].get("tick", 0) and
              state["playing"] == moving and geometry(state, where) == proof[name]["views"],
              f"Missing or mismatching colour, ID, depth or counters in {name}")
        if moving:
            motion(state)
    for rows in (540, 720, 1080):
        where = root/f"ui-{rows}"
        for label in ("first", "crossing", "underwater", "overlap", "too_steep",
                      "rock", "ball", "dry", "bridge", "placed", "play"):
            state = read(where/f"{label}.json")
            shape = decoded(where/f"{label}.png").shape
            check(shape == (rows, rows*16//9, 3) and state["cursor"]["clipped"] == 0 and
                  state["motion_tick"] == 0, f"UI mismatch in {label} at {rows}p")
            if label in ("underwater", "overlap", "too_steep"):
                check(state["cursor"]["result"] == label.upper() and state["revision"] == 6,
                      "Missing warning or invalid placement committed")
    check([item["edit"] for item in info["latency"]] == ["path", "bridge", "rock"], "Incomplete edits")
    for item in info["latency"]:
        where = root/"latency"/item["edit"]
        old, new = (decoded(where/f"window-{side}.png") for side in ("before", "after"))
        start, window, png = item["monotonic_ns"]
        check(item["tick"] == 0 and item["before"][0]+1 == item["after"][0] and
              item["before"][1] != item["after"][1] and item["after"] ==
              list(revision(read(where/"after/report.json"))) == list(revision(read(where/"accepted.json"))) and
              changed(old, new, AREA) == item["pixels"] > 350 and
              np.array_equal(new[AREA], decoded(where/"after"/VIEW)[AREA]) and
              0 < (window-start)/1e6 == item["e2e_change_to_window_ms"] <= 250 and
              window < png and (png-start)/1e6 == item["e2e_change_to_png_ms"] < 2000, "Edit feedback")
    cycles = read(root/"transport/cycles.json")
    history = read(root/"transport/history.json")
    check(len(cycles) == 10 and all(c["before"] == c["after"] and
          [b["fracture_tick"] for b in c["planks"]] == [195, 0, 0, 0, 0, 0] for c in cycles) and
          history["queued"]["world_hash"] == history["redone"]["world_hash"] and
          history["initial"]["world_hash"] == history["restored"]["world_hash"], "Stop drift")


def verify(root, binaries):
    info = read(root/"bridge.json")
    commands = read(root/"commands.json")
    tools = commands["binary_sha256"]
    check(set(tools) == {"wind_editor", "rendercheck", "worldctl", "ball_tests"} and
          all(sha(binaries/tool) == digest for tool, digest in tools.items()), "Different build")
    check("clip" in info and "gameplay" in info, "Full verification requires --clip --bench")
    verify_traces(root, commands["commands"])
    verify_edits(root, info)
    verify_clip(root, info["clip"])
    rows = []
    for index in range(4):
        for variant in "AB":
            name = f"{index}-{variant}"
            state = read(root/f"gameplay/{name}.json")
            result = gameplay_result(state, name, index == 0, variant == "A")
            if result is not None:
                rows.append(result)
    check(rows == info["gameplay"] == read(root/"gameplay/summary.json"), "Stale native benchmark")
    cold = read(root/"cold/capture.json")
    warm = read(root/"warm/results.json")
    check([s["tick"] for s in cold["samples"]] == list(range(177, 207)), "Wrong capture sequence")
    medians = [statistics.median(s["bytes"] for s in warm["samples"][i:i+5]) for i in range(0, 30, 5)]
    check(medians == warm["medians"] and not all(x < y for x, y in zip(medians, medians[1:])),
          "Wrong VRAM medians or sustained growth")
    for sample in cold["samples"]:
        where = root/"cold"/f"frame-{sample['tick']:03}"
        report = read(where/"report.json")
        safe_gpu(report, False)
        motion(report)
        check(sha(where/"report.json") == sample["report_sha256"] and
              geometry(report, where) == sample["views"], "Cold capture mismatch")
    check(len(cold["samples"]) == len(warm["samples"]) == 30 and
          p95([s["wall_ms"] for s in cold["samples"]]) == info["rendercheck_p95_ms"] < 2000 and
          p95([s["ms"] for s in warm["samples"]]) == info["edit_p95_ms"] <= 250 and
          max(warm["medians"])-min(warm["medians"]) == warm["drift_bytes"] <= 64*1024**2 and
          read(root/"horizons/difference/report.json")["mae_rgb8"] == info["gtao_mae_rgb8"] < .05,
          "Timing, drift or native GTAO mismatch")
    print("Verified WIND-5 artifacts", root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    args = parser.parse_args()
    try:
        verify(args.root, args.bin)
    except (OSError, ValueError, RuntimeError, KeyError, sp.SubprocessError, IndexError, TypeError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
