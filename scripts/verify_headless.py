#!/usr/bin/env python3
"""Exercise fixed-clock editor scripts, real IPC, software pause and direct MP4 readback."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess as sp
import sys
import time

import numpy as np

from bridge_window import EXAMPLE, SCENE, START, VIEWS, track_clip
from editor_window import CLOCK, Proof, changed, check, decoded, ms, revision, safe_gpu, save, sha
from headless_window import audit_native_tests

SCRIPTS = Path("examples/headless")


def preflight(proof, name, *args, expected=0):
    command = ["python3", "-B", "scripts/preflight_visual.py", *map(str, args)]
    result = sp.run(command, env=proof.env, text=True, capture_output=True, timeout=30)
    proof.events.append({"command": command, "exit": result.returncode})
    report = json.loads(result.stdout)
    save(proof.out/(name+".json"), report)
    check(result.returncode == report["exit_code"] == expected, f"{name}: {report}")
    return report


def fixed(proof, name, script, *args, height=540, expected=0, code="OK", timeout=15):
    folder = proof.out/name
    if isinstance(script, dict):
        source = proof.out/(name+".json")
        save(source, script)
        script = source
    if not args:
        args = ("examples/editor/scene.json",)
    result = proof.run("wind_editor", *args, "--headless", "--validate", "--height", height,
                       "--script", script, "--out", folder, expected=expected, code=code, timeout=timeout)
    if expected != 2:
        safe_gpu(result)
        check(result == json.loads((folder/"report.json").read_text()) and
              result["render_target"] == "offscreen", "Stale editor output")
    else:
        check(not folder.exists() and not result["device"], "Invalid script initialized graphics")
    return folder


def panels(proof):
    data = {"schema": 1, "events": [{"event": "key", "key": "e"}]}
    results = {}
    for case, overrides in (("right", {"panel_width": 186}), ("bottom", {"panel_height": 145}),
                            ("intact", {})):
        broken = bool(overrides)
        folder = fixed(proof, case, dict(data, **overrides), SCENE, expected=3 if broken else 0,
                       code="LAYOUT_CLIPPED" if broken else "OK")
        result = preflight(proof, case+"-gate", "--layout", folder/"layout.json",
                           expected=3 if broken else 0)
        if broken:
            axis = 2 if case == "right" else 3
            check(any(w["label"] == "Holzsteg (6 Bohlen)" and w["text_rect"][axis] > w["clip_rect"][axis]
                      for w in result["layout"]["examples"]), "Wrong clipping failure")
        results[case] = result["status"]
    missed = fixed(proof, "miss", {"schema": 1, "events": [{"event": "click", "x": 26, "y": 79}]},
                   expected=3, code="MISSED_CLICK")
    check(json.loads((missed/"events.jsonl").read_text())["action"] == "miss", "Missing event diagnosis")
    fixed(proof, "no-widget", {"schema": 1, "events": [{"event": "click", "widget": "Fehlendes Ziel"}]},
          expected=3, code="WIDGET_MISSING")
    fixed(proof, "disabled", {"schema": 1, "events": [{"event": "key", "key": "p"},
                                                       {"event": "click", "widget": "Play"}]},
          expected=3, code="WIDGET_UNAVAILABLE")
    fixed(proof, "assertion", {"schema": 1, "events": [{"event": "key", "key": "w",
                                                        "expect": {"tool": "rock"}}]},
          expected=3, code="EVENT_MISMATCH")
    fixed(proof, "early-close", {"schema": 1, "events": [{"event": "key", "key": "escape"},
                                                          {"event": "capture"}]},
          expected=3, code="SCRIPT_INCOMPLETE")
    for name, event in (("bad-coordinate", {"event": "move", "x": -1, "y": 5}),
                        ("bad-capture", {"event": "capture", "capture": "../outside"}),
                        ("unknown-field", {"event": "wait", "frames": 2, "extra": False}),
                        ("unbounded-wait", {"event": "wait", "frames": 2**64-1})):
        fixed(proof, name, {"schema": 1, "events": [event]}, expected=2, code="INVALID_SCRIPT")
    tabs = {"schema": 1, "events": [{"event": "capture", "capture": "brush"}]}
    for widget, name in (("See", "lake"), ("Pegel", "level"), ("Weg", "path"), ("Platzieren", "place"),
                         ("Holzsteg (6 Bohlen)", "bridge"), ("Kamera 1", "camera"), ("Licht", "light"),
                         ("GTAO", "gtao"), ("Schatten", "shadows")):
        tabs["events"].append({"event": "click", "widget": widget, "capture": name})
    for height in (540, 720, 1080):
        name = f"panels-{height}"
        folder = fixed(proof, name, tabs, height=height)
        results[name] = preflight(proof, name+"-gate", "--layout", folder/"layout.json")["layout"]
        for event in tabs["events"]:
            rgb = decoded(folder/event["capture"]/"rgb.png")
            check(rgb.shape == (height, height*16//9, 3) and np.ptp(rgb) > 160, "Empty or resized UI")
    return results


def plane_parity(proof):
    # Optional ID/depth readback must never erase the editor's brush on
    # individual video frames. Keep the pointer over the terrain during pause.
    events = [{"event": "move", "x": 530, "y": 305, "capture": "over"},
              {"event": "wait", "frames": 2, "capture": "held"},
              {"event": "key", "key": "p", "capture": "paused", "expect": {"gpu_paused": True}},
              {"event": "key", "key": "p", "capture": "resumed", "expect": {"gpu_paused": False}},
              {"event": "move", "x": 110, "y": 36, "capture": "outside"}]
    # Pin time so the exposure meter and TAA cannot change pixels between pointer samples.
    rgb, planes = [fixed(proof, name, {"schema": 1, "events": events, "planes": enabled},
                         "examples/editor/scene.json", "--tick", 0)
                   for name, enabled in (("brush-rgb", False), ("brush-planes", True))]
    check(sha(rgb/"layout.json") == sha(planes/"layout.json"), "Readback changed the UI layout")
    images = {}
    for event in events:
        name = event["capture"]
        images[name] = decoded(planes/name/"rgb.png")
        check(np.array_equal(images[name], decoded(rgb/name/"rgb.png")),
              f"ID/depth readback changed editor pixels at {name}")
        for plane in ("id.u32.bin", "depth.f32.bin"):
            path = planes/name/plane
            check(path.stat().st_size == 960 * 540 * 4 and not (rgb/name/plane).exists() and
                  sha(path) == sha(planes/"outside"/plane), f"Brush changed {plane} at {name}")
    ring = changed(images["over"], images["outside"])
    check(ring > 1000 and not changed(images["paused"], images["outside"]) and
          all(not changed(images["over"], images[s]) for s in ("held", "resumed")),
          "Expected a visible brush, clean frozen scene and restored brush")
    return {"brush_pixels": ring, "matching_frames": len(events)}


def workflow(proof, name, video):
    # The script writes a scene on Ctrl+S. Only the copy inside this proof is editable.
    root = proof.out/name
    root.mkdir()
    folder = root/"editor"
    scene = root/"draft.json"
    endpoint = root/"live.sock"
    shutil.copyfile(START, scene)
    undo = root/"undo.json"
    save(undo, {"schema": 1, "id": "paused-undo", "op": "undo"})
    command = list(map(str, (proof.bin/"wind_editor", scene, "--headless", "--validate", "--views", VIEWS,
                             "--height", 720, "--script", SCRIPTS/"bridge.json", "--out", folder,
                             "--ipc", endpoint)))
    if video:
        command.extend(["--video", str(folder/"window.mp4")])
    start = CLOCK()
    with (root/"editor.stderr").open("w") as log, sp.Popen(
            command, stdout=sp.PIPE, stderr=log, env=proof.env, text=True) as editor:

        def await_state(predicate):
            deadline = time.monotonic()+25
            while time.monotonic() < deadline:
                check(editor.poll() is None, f"Editor exited early, see {root}/editor.stderr")
                if endpoint.exists():
                    state = proof.run("worldctl", "--ipc", endpoint, "status", timeout=5)
                    if predicate(state):
                        return state
                time.sleep(.025)
            raise TimeoutError("Missing IPC barrier")

        try:
            active = await_state(lambda d: d["presented_frames"] >= 2)
            busy = proof.run("rendercheck", "capture", scene, "--out", root/"refused",
                             expected=5, code="GPU_BUSY", timeout=2)
            check(not busy["device"] and not (root/"refused").exists(), "Contended GPU initialized")
            proof.run("worldctl", "--ipc", endpoint, "apply", EXAMPLE/"rock.json",
                      "--if-revision", active["revision"])
            paused = await_state(lambda d: d["gpu_paused"])
            rendered, _ = proof.capture(scene, root/"while-paused", "--views", VIEWS)
            check(revision(paused) == revision(rendered), "Paused rendercheck did not see the saved draft")
            proof.run("worldctl", "--ipc", endpoint, "apply", undo, "--if-revision", paused["revision"])
            output, _ = editor.communicate(timeout=20)
        finally:
            if editor.poll() is None:
                editor.kill()
                editor.wait()
            proof.events.append({"command": command, "exit": editor.returncode, "ms": ms(start)})
    result = json.loads(output)
    check(editor.returncode == 0 and not endpoint.exists() and
          result == json.loads((folder/"report.json").read_text()), f"Failed editor proof: {result['code']}")
    safe_gpu(result)
    check(result["gpu_pauses"] == result["gpu_resumes"] == 1 and result["ipc_changes"] == 2 and
          result["render_target"] == "offscreen" and result["clipped"] == 0, "Incomplete GPU/IPC loop")
    return folder


def verify_steps(folder):
    layout = json.loads((folder/"layout.json").read_text())["frames"]
    entries = [json.loads(line) for line in (folder/"events.jsonl").read_text().splitlines()]
    steps = [e for e in entries if e["event"] != "ipc"]
    events = json.loads((SCRIPTS/"bridge.json").read_text())["events"]
    check([s["input"] for s in steps] == events and len(layout) == steps[-1]["frame"]+1,
          "Incomplete script or frame trace")
    check([(e["action"], e["revision"], e["gpu_paused"]) for e in entries if e["event"] == "ipc"] ==
          [("apply", 6, False), ("apply", 16, True)], "Missing real IPC receipts")
    prior = 0
    shots = {}
    for number, row in enumerate(steps):
        frame, event = row["frame"], row["input"]
        check(prior < row["action_frame"] <= frame < len(layout) and row["step"] == number and row["event"] == event["event"] and
              row["code"] == row["action_code"] == "OK" and row["action"] not in ("miss", "unhandled") and
              all(row[key] == expected for key, expected in event.get("expect", {}).items()),
              f"Missing or mismatched action in step {number}")
        if "widget" in event:
            check(row["widget"] == event["widget"] and row["widget_id"] and
                  any(w["id"] == row["widget_id"] and w["label"] == row["widget"] and
                      w["activated"] and not w["disabled"] for f in layout[prior+1:frame+1]
                      for panel in f["panels"] for w in panel["widgets"]), "Missing ImGui activation")
        if "capture" in event:
            name = event["capture"]
            check(json.loads((folder/name/"report.json").read_text()) == row, "Stale per-frame state")
            shots[name] = row
        prior = frame
    for names in (("opening", "bank"), ("path", "undo", "frozen", "resumed"),
                  ("placed", "play", "water", "stop", "redo", "paused", "final")):
        check(len({shots[name]["world_hash"] for name in names}) == 1, "Undo, redo or Stop changed draft")
    check(shots["frozen"]["visible_world_hash"] == shots["paused"]["world_hash"] !=
          shots["resumed"]["visible_world_hash"] == shots["frozen"]["world_hash"],
          "Software frame mislabeled with a newer draft")
    # A keyboard command acts on key-down, one frame before its idle acknowledgement.
    return {name: row["action_frame"] for name, row in shots.items()}


def movie(proof, folder, frames, count):
    path = folder/"window.mp4"
    probe = ["ffprobe", "-v", "error", "-count_frames", "-show_streams", "-of", "json", str(path)]
    streams = json.loads(sp.check_output(probe, timeout=30))["streams"]
    track = track_clip(path, count)
    proof.events.extend({"command": command, "exit": 0} for command in [probe, track["decoder"]])
    save(proof.out/"decoded.json", track)
    check(len(streams) == 1 and streams[0]["codec_name"] == "h264" and
          streams[0]["avg_frame_rate"] == "30/1" and int(streams[0]["nb_read_frames"]) == count and
          (streams[0]["width"], streams[0]["height"]) == (1280, 720), "Incorrect direct MP4 stream")

    def interval(start, end, field):
        return [r[field] for r in track["rows"][frames[start]:frames[end]] if r[field] is not None]

    before = interval("placed", "play", "plank_y")
    roll = interval("play", "loaded", "ball_x")
    fall = interval("loaded", "water", "plank_y")
    after = interval("stop", "undo", "plank_y")
    check(len(before) >= 10 and len(after) >= 10 and abs(np.median(before)-np.median(after)) < 2 and
          len(fall) >= 14 and len(set(fall)) >= 8 and max(fall)-np.median(before) > 24 and
          len(roll) >= 70 and np.ptp(roll) > 300 and not interval("undo", "redo", "plank_y"),
          "Decoded MP4 is missing the ball approach, fracture, Stop or undo")
    return {"frames": count, "sha256": track["sha256"], "fall_px": float(max(fall)-np.median(before)),
            "travel_px": float(np.ptp(roll))}


def compare_scripts(first, second):
    # Exclude timing/device reports and the optional encoder. Captured PNG bytes,
    # depth/ID planes, all frame layouts and the complete event log must match.
    def hashes(path):
        return {p.relative_to(path).as_posix(): sha(p) for p in path.rglob("*")
                if p.suffix in (".png", ".bin") or p.name in ("layout.json", "events.jsonl")}
    left, right = hashes(first), hashes(second)
    check(left == right, f"Non-deterministic replay: {[k for k in left if left[k] != right.get(k)]}")
    return left


def verify(proof):
    summary = {"panels": panels(proof), "plane_parity": plane_parity(proof)}
    # The classic brush workflow uses the explicit editable scene.
    standard = fixed(proof, "standard", SCRIPTS/"events.json", "examples/editor/scene.json",
                     "--video", proof.out/"standard.mp4")
    preflight(proof, "standard-motion", "--before", standard/"opening", "--after", standard/"stroke",
              "--box", "[225,82,925,470]", "--motion", "--min-changed", "1000")
    preflight(proof, "standard-ink", standard/"camera/rgb.png", "--check-panel-clip",
              '{"box":[135,197,228,215],"threshold":110,"min_ink":75,"min_width":62,"margin":6}')
    folder = workflow(proof, "workflow", True)
    frames = verify_steps(folder)
    summary["layout"] = preflight(proof, "workflow-layout", "--layout", folder/"layout.json")["layout"]
    summary["video"] = movie(proof, folder, frames, summary["layout"]["frames"])
    for first, last in (("bank", "stroke"), ("path", "placed"), ("loaded", "fall"),
                        ("frozen", "resumed"), ("paused", "frozen"), ("stroke", "stroke")):
        key = first+"-"+last
        expected = 3 if first == last or first == "paused" else 0
        gate = preflight(proof, key, "--before", folder/first, "--after", folder/last,
                         "--box", "[342,112,1230,630]", "--min-changed", "1000", "--motion", expected=expected)
        summary[key] = gate["views"][0]
        if expected:
            check(gate["views"][0]["changed_rgb"] == gate["views"][0]["changed_ids"] ==
                  gate["views"][0]["changed_depth"] == 0, "Frozen frame drifted")
    repeat = workflow(proof, "repeat", False)
    hashes = compare_scripts(folder, repeat)
    save(proof.out/"replay-sha256.json", hashes)
    summary.update(status="PASS", identical_files=len(hashes))
    save(proof.out/"headless.json", summary)
    print("PASS", proof.out/"headless.json", summary["video"], flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    args = parser.parse_args()
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a new directory under runs/")
    audit_native_tests(args.out)
    proof = Proof(args.out, args.bin)
    try:
        verify(proof)
    finally:
        proof.finish()


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError, sp.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
