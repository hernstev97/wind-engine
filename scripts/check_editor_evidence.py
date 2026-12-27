#!/usr/bin/env python3
"""Read back WIND-4 evidence without opening a window, socket or graphics device."""
import argparse
import json
import math
from pathlib import Path
import subprocess as sp
import sys

import numpy as np

from bench_editor import verify_gameplay
from editor_window import POND, changed, check, decoded, exact, revision, safe_gpu, sha
from terrain_pixels import planes


def load(path):
    return json.loads(path.read_text())


def edit(before, after):
    pair = [load(p/"report.json") for p in (before, after)]
    a, b = pair
    for report in pair:
        safe_gpu(report)
        check(report["tick"] == report["motion_tick"] == 0 and not report["playing"]
              and len(report["views"]) == 3, "Live tick in a still pair")
    check(b["revision"] == a["revision"]+1 and a["world_hash"] != b["world_hash"] and
          a["camera_pose"] == b["camera_pose"], "Stale edit or changed camera")
    old, new = (decoded(p/"view-0/rgb.png") for p in (before, after))
    pixels = changed(old, new, POND)
    old_ids, old_z = planes(before/"view-0")
    new_ids, new_z = planes(after/"view-0")
    raised = (old_ids == 2) & (new_ids == 1)
    check(pixels > 4000 and raised.sum() > 1500 and np.median((old_z-new_z)[raised]) > .3,
          "Missing registered geometry change")
    return pixels, int(raised.sum())


def clips(root):
    for name in ("window", "reload"):
        file = root/(name+".mp4")
        receipt = load(root/(name+"-recording")/"receipt.json")
        check(sha(file) == receipt["sha256"], "Stale recording")
        data = json.loads(sp.check_output(["ffprobe", "-v", "error", "-count_frames",
                                           "-select_streams", "v:0", "-show_streams", "-of", "json", file]))
        stream = data["streams"][0]
        check(stream["codec_name"] == "h264" and stream["avg_frame_rate"] == "30/1"
              and (stream["width"], stream["height"]) == (1280, 720)
              and int(stream["nb_read_frames"]) == len(receipt["samples"]) == 300 and
              len({s["raw_sha256"] for s in receipt["samples"]}) >= (120 if name == "window" else 10),
              "Missing frames or inactive clip")
        for index, sample in enumerate(receipt["samples"]):
            observed = (sum(sample["read_ns"])/2-receipt["start_ns"])/1e6
            check(abs(observed-index*1000/30) < 70, "Non-real-time samples")
        states = {e["label"]: e["state"] for e in receipt["events"]}
        if name == "window":
            check(states["roll"]["ball_tick"] >= 300 and states["ipc"]["ipc_changes"] == 1 and
                  states["undo"]["world_hash"] == states["raise"]["world_hash"] and
                  states["pause"]["gpu_paused"] and states["resume"]["gpu_resumes"] == 1,
                  "Incomplete live sequence")
        else:
            check(states["restore shader"]["shader_reloads"] == 3 and
                  states["restore model"]["asset_reloads"] == 3 and
                  states["descriptor"]["diagnostic"] == "SHADER_LAYOUT", "Missing live reload")


def verify(root, binaries=None):
    info = load(root/"editor.json")
    commands = load(root/"commands.json")
    if binaries:
        for tool, digest in commands["binary_sha256"].items():
            check(sha(binaries/tool) == digest, f"Different {tool} in evidence")
    ipc, design, hot = (root/name for name in ("ipc", "design", "reload"))
    feedback = load(ipc/"feedback.json")
    pixels, raised = edit(ipc/"before", ipc/"after")
    check(pixels == feedback["changed_pond_pixels"] and raised == feedback["water_to_land_pixels"],
          "Inconsistent measured edit")
    for folder, frames in (("after", ("window-after", "resumed", "redo", "paused", "frozen-after-undo")),
                           ("before", ("window-before", "undo", "resumed-undo"))):
        image = decoded(ipc/folder/"view-0/rgb.png")
        for frame in frames:
            check(exact(image, decoded(ipc/(frame+".png"))), f"IPC frame drift in {frame}")
        report = load(ipc/folder/"report.json")
        check(list(revision(report)) == feedback[folder], "Unexpected revision")
    start, visible, end = feedback["monotonic_ns"]
    check(0 < (visible-start)/1e6 == feedback["e2e_change_to_window_ms"] <= 250 and
          visible < end and (end-start)/1e6 == feedback["e2e_change_to_png_ms"] < 2000,
          "Invalid end-to-end clock")
    busy = [c for c in commands["commands"] if c.get("code") == "GPU_BUSY"]
    owner = load(ipc/"lock-owner.json")
    blocked = load(ipc/"blocked-resume.json")
    capture, = (c for c in commands["commands"] if c["command"][-1].endswith("/ipc/during-pause"))
    check(owner["pid"] > 0 and capture["exit"] == 0 and
          capture["start_ns"] <= owner["lock_observed_ns"] <= owner["release_ns"] <=
          capture["start_ns"] + capture["ms"]*1e6 and owner["release_ns"] <= owner["rejection_ns"]
          and blocked["gpu_paused"] and blocked["diagnostic"] == "GPU_BUSY" and
          blocked["presented_frames"] == load(ipc/"paused.json")["presented_frames"],
          "Missing live lock collision")
    client, = (c for c in commands["commands"] if "inputs" in c and
               c["command"][1].endswith("/ipc/draft.json"))
    inputs = client["inputs"]
    blocked_up = next(i for i, event in enumerate(inputs) if event["ns"] == owner["release_ns"])
    collision, lost, gained, press, release = inputs[blocked_up:blocked_up+5]
    check(not lost["focus"] and gained["focus"] and press["action"] == "down" and
          release["action"] == "up" and collision["pointer"] == press["pointer"] == release["pointer"]
          and not load(ipc/"resumed.json")["gpu_paused"], "Lost stationary click after focus change")
    check(len(busy) == 2 and all(c["exit"] == 5 and c["ms"] < 2000 for c in busy) and
          feedback["rejected_resume"] == "GPU_BUSY" and
          load(ipc/"during-pause/report.json")["exit_code"] == 0, "Missing GPU handoff")
    cycles = load(design/"cycles.json")
    check(len(cycles) == 10 and all(c["before"] == c["after"] and
          c["camera_before"] == c["camera_after"] != c["during"] for c in cycles), "Draft drift")
    tracks = []
    for label in ("bank", "basin", "undo-basin"):
        report = load(design/(label+".scene-tick300")/"report.json")
        check(report["ball_tick"] == 300 and report["playing"], "Different trajectory tick")
        tracks.append(report["ball_position_m"])
    check(tracks[0] == tracks[2] and math.dist(*tracks[:2]) == info["design"]["delta_m"] >= 1,
          "Trajectory mismatch")
    for good, bad in (("window-scene", "broken-scene"), ("window-shader", "broken-syntax"),
                      ("window-shader", "broken-layout"), ("window-shader", "resumed-shader"),
                      ("window-blue", "broken-gltf"), ("window-blue", "broken-binary"),
                      ("window-blue", "broken-texture"), ("window-blue", "resume-broken-file")):
        check(exact(decoded(hot/(good+".png")), decoded(hot/(bad+".png"))), f"Stale fallback {bad}")
    for path in root.glob("**/editor.json"):
        if path.parent != root:
            data = load(path)
            safe_gpu(data, path.parent.name not in ("warm", "window-recording", "reload-recording"))
    if info["clips"]:
        clips(root)
    if info["benchmark"]:
        for index in range(4):
            for variant in "AB":
                verify_gameplay(load(root/f"gameplay/{index}-{variant}.json"), index == 0, variant == "A")
        cold = load(root/"cold/capture.json")
        times = []
        for record in cold["samples"]:
            folder = root/"cold"/f"start-{record['tick']:02}"
            check(sha(folder/"report.json") == record["report_sha256"] and all(
                sha(folder/f"view-{i}/rgb.png") == digest for i, digest in enumerate(record["rgb_sha256"])),
                "Different rendercheck artifacts")
            times.append(record["wall_ms"])
        check(len(times) == 30 and sorted(times)[28] == cold["nearest_rank_p95_ms"] < 2000,
              "Incomplete process timings")
    print("Verified native window, contact trajectories, IPC, lock handoff, reloads and timings")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--out", type=Path)
    source.add_argument("--pair", nargs=2, type=Path)
    parser.add_argument("--bin", type=Path)
    args = parser.parse_args()
    if args.pair:
        print(edit(*args.pair))
    else:
        verify(args.out, args.bin)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
