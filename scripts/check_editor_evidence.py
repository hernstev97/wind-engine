#!/usr/bin/env python3
"""Read back WIND-4 evidence without opening a window, socket or graphics device."""
import argparse
import json
import math
from pathlib import Path
import subprocess as sp
import sys

import numpy as np

from bench_editor import verify_gameplay, visible
from editor_layout import verify_traces
from editor_window import POND, changed, check, decoded, exact, revision, safe_gpu, sha
from terrain_pixels import planes

RECORDINGS = ("window", "basin", "reload")


def load(path):
    return json.loads(path.read_text())


def camera_help(image):
    # Check all three right-aligned hints, including the longer "Schwenken".
    # Leave room between the last ink pixel and the panel edge at 230.
    scale = image.shape[0]/540
    for y, width in ((185, 39), (206, 62), (227, 39)):
        text = image[round((y-9)*scale):round((y+9)*scale), round(135*scale):round(228*scale)]
        _, ink = np.nonzero(text.min(axis=2) > 110)
        check(len(ink) >= 75*scale**2 and np.ptp(ink) >= width*scale and
              213 <= 135 + ink.max()/scale <= 221, "Missing or clipped camera hint")


def finish_views(design):
    views = design/"finish-views.json"
    records = {}
    for label in ("bank", "basin", "undo-basin"):
        folder = design/(label+".scene-tick300")
        report = load(folder/"report.json")
        safe_gpu(report)
        check(report["ball_tick"] == report["tick"] == report["motion_tick"] == 300
              and report["ball_position_m"] == report["ball_at_300_m"] and report["playing"]
              and report["ball_contact"] and report["ball_id"] == (report["object_ids"]["ball"] | 1 << 31)
              and len(report["views"]) == 3, "Missing ball contact at tick 300")
        records[label] = {"end_m": report["ball_position_m"], "world_hash": report["world_hash"],
                          "views": visible(folder, report, views)}
    first, second, restored = records.values()
    check(first == restored, "Undo failed to restore endpoint, object IDs, depth or pixels")
    offsets = [math.dist(a["ball_center"], b["ball_center"])
               for a, b in zip(first["views"], second["views"], strict=True)]
    check(min(offsets) >= 30 and first["world_hash"] != second["world_hash"],
          "Indistinguishable endpoints")
    return {"tracks": records, "separation_px": offsets}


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
    rolls = {}
    for name in RECORDINGS:
        file = root/(name+".mp4")
        receipt = load(root/(name+"-recording")/"receipt.json")
        check(sha(file) == receipt["sha256"], "Stale recording")
        data = json.loads(sp.check_output(["ffprobe", "-v", "error", "-count_frames",
                                           "-select_streams", "v:0", "-show_streams", "-of", "json", file]))
        stream = data["streams"][0]
        check(stream["codec_name"] == "h264" and stream["avg_frame_rate"] == "30/1"
              and (stream["width"], stream["height"]) == (1280, 720)
              and int(stream["nb_read_frames"]) == len(receipt["samples"]) == 300 and
              len({s["raw_sha256"] for s in receipt["samples"]}) >= (10 if name == "reload" else 120),
              "Missing frames or inactive clip")
        for index, sample in enumerate(receipt["samples"]):
            observed = (sum(sample["read_ns"])/2-receipt["start_ns"])/1e6
            check(abs(observed-index*1000/30) < 70, "Non-real-time samples")
        states = {e["label"]: e["state"] for e in receipt["events"]}
        if name != "reload":
            check(states["roll"]["ball_tick"] >= 300 and
                  np.ptp(np.array(receipt["red_cap_centers_from_frame_60"])[:, 0]) > 160,
                  "No visible rolling ball")
            rolls[name] = states
        if name == "window":
            check(states["ipc"]["ipc_changes"] == 1 and
                  states["undo"]["world_hash"] == states["raise"]["world_hash"] and
                  states["pause"]["gpu_paused"] and states["resume"]["gpu_resumes"] == 1,
                  "Incomplete live sequence")
        elif name == "basin":
            check(revision(states["bank"]) == revision(rolls["window"]["raise"]) and
                  json.loads(states["lake"]["last_command"])["op"] == "lake" and
                  states["undo"]["world_hash"] == states["bank"]["world_hash"] and
                  states["redo"]["world_hash"] == states["lake"]["world_hash"],
                  "Basin clip lost the original stroke or its history")
        else:
            check(states["restore shader"]["shader_reloads"] == 3 and
                  states["restore model"]["asset_reloads"] == 3 and
                  states["descriptor"]["diagnostic"] == "SHADER_LAYOUT", "Missing live reload")
    first, second = (sample["roll"] for sample in rolls.values())
    check(first["camera_pose"] == second["camera_pose"] and
          math.dist(first["ball_at_300_m"], second["ball_at_300_m"]) >= 1, "Unmatched roll clips")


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
    camera_help(decoded(design/"camera-saved.png"))
    check(sha(design/"finish-views.json") == info["example_sha256"]["finish-views.json"],
          "Unregistered endpoint cameras")
    endpoints = finish_views(design)
    tracks = [value["end_m"] for value in endpoints["tracks"].values()]
    check(endpoints == load(design/"endpoints.json") and
          tracks == [info["design"][name] for name in ("bank", "basin", "undo")] and
          math.dist(*tracks[:2]) == info["design"]["delta_m"] >= 1, "Trajectory mismatch")
    contacts = design/"contacts"
    replay = load(contacts/"result.json")
    check(replay in commands["commands"] and replay["exit"] == 0 and
          "matching_ticks=300" in replay["stdout"] and
          sha(contacts/"scene.json") == info["example_sha256"]["scene.json"] and
          all(sha(contacts/f"{name}.json") == sha(design/f"{name}.command.json")
              for name in ("bank", "basin")), "Contact replay differs from mouse input")
    for good, bad in (("window-scene", "broken-scene"), ("window-shader", "broken-syntax"),
                      ("window-shader", "broken-layout"), ("window-shader", "resumed-shader"),
                      ("window-blue", "broken-gltf"), ("window-blue", "broken-binary"),
                      ("window-blue", "broken-texture"), ("window-blue", "resume-broken-file")):
        check(exact(decoded(hot/(good+".png")), decoded(hot/(bad+".png"))), f"Stale fallback {bad}")
    # Native video and warm timings run separately from the sync-validation pass.
    timed = {root/"warm", *(root/(name+"-recording") for name in RECORDINGS)}
    for path in root.glob("**/editor.json"):
        if path.parent != root:
            data = load(path)
            safe_gpu(data, path.parent not in timed)
    verify_traces(root, commands["commands"])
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
    print("Verified editor frames, contact trajectories, IPC, lock handoff, reloads and timings")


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
