"""Native editor interactions and matched diagnostics for the robot acceptance run."""

import json
import math
import os
from pathlib import Path
import shutil
import subprocess as sp

import numpy as np
from PIL import Image

from bridge_window import draft
from editor_layout import inspect_layout
from editor_window import AREA, CLOCK, Editor, changed, check, revision, save, sha
from grass_evidence import read
from headless_window import without_display
from robot_evidence import EXAMPLE, ROBOT, SCENE, gait, load, look, resets, tracks
from verify_grass import inspect
from verify_headless import fixed, preflight
from water_editor import rows, run_media


def cycle_script():
    away = dict(event="move", x=5, y=8)
    steps = [away, dict(event="wait", frames=3, capture="base")]
    for i in range(10):
        steps += [dict(event="click", widget="Play", expect=dict(playing=True)),
                  dict(event="key_down", key="shift"), dict(event="key_down", key="w"),
                  dict(event="wait", frames=172, capture=f"loaded-{i}"),
                  dict(event="click", widget="Stopp", expect=dict(playing=False, motion_tick=0)),
                  away, dict(event="wait", frames=3, capture=f"reset-{i}")]
    return dict(schema=1, planes=True, events=steps)


def rollback(proof):
    root = fixed(proof, "cycles", cycle_script(), SCENE, *ROBOT, "--views", EXAMPLE/"chase.json",
                 "--grass", timeout=180)
    preflight(proof, "reset-layout", "--layout", root/"layout.json")
    return resets(root)


def controls(proof):
    events = [
        dict(event="wait", frames=3, capture="legacy", expect=dict(character="ball")),
        dict(event="click", widget="Roboter", capture="chosen", expect=dict(character="robot")),
        dict(event="click", widget="Play", expect=dict(playing=True)),
        dict(event="key_down", key="a"),
        dict(event="wait", frames=24, capture="left"),
        dict(event="focus", focused=False),
        dict(event="focus", focused=True),
        dict(event="wait", frames=20, capture="halted"),
        dict(event="click", widget="Stopp", expect=dict(playing=False)),
        dict(event="click", widget="Kugel", capture="legacy-again", expect=dict(character="ball")),
        dict(event="key", key="space", expect=dict(playing=True)),
        dict(event="wait", frames=10, capture="rolling"),
        dict(event="key", key="space", expect=dict(playing=False))]
    flags = (SCENE, "--views", EXAMPLE/"views.json")
    # Compare identical poses across camera changes without carrying the previous
    # view's adapted luminance into the byte-for-byte restoration checks.
    fixed(proof, "switch", dict(schema=1, planes=True, events=events), *flags, "--no-auto-exposure", timeout=30)
    toggle = [e for e in events if e.get("capture") in {"legacy", "chosen", "legacy-again"}]
    fixed(proof, "refocus", dict(schema=1, planes=True, events=toggle), SCENE,
          "--character", "ball", "--no-auto-exposure")
    panel = [dict(event="wait", frames=3, capture="chosen", expect=dict(character="robot")),
             dict(event="click", widget="Platzieren"),
             dict(event="click", widget="Start versetzen"),
             dict(event="click", widget="Kugel", capture="ball", expect=dict(character="ball")),
             dict(event="click", widget="Kugel versetzen"),
             dict(event="click", widget="Roboter", capture="restored", expect=dict(character="robot"))]
    open_panel = fixed(proof, "panel-switch", dict(schema=1, planes=True, events=panel),
                       *flags, *ROBOT, "--no-auto-exposure")
    preflight(proof, "switch-layout", "--layout", open_panel/"layout.json")
    bad = [dict(event="click", widget="Play"), dict(event="click", widget="Kugel")]
    fixed(proof, "locked", dict(schema=1, events=bad), *flags, *ROBOT, expected=3, code="WIDGET_MISSING")
    fixed(proof, "bad-key", dict(schema=1, events=[dict(event="key_down", key="q")]), *flags,
          *ROBOT, expected=2, code="INVALID_SCRIPT")
    # Use the same input sequence for an actual override, then load the shipped defaults.
    tape = dict(schema=1, events=[dict(event="click", widget="Play"), dict(event="key_down", key="w"),
                                  dict(event="wait", frames=30, capture="sample")])
    slow = proof.out/"slower.json"
    save(slow, dict(schema=1, walk_m_s=.62))
    for name, spec in (("tuned", slow), ("standard", EXAMPLE/"movement-spec.json")):
        fixed(proof, name, tape, SCENE, *ROBOT, "--movement-spec", spec)
    return verify_controls(proof.out)


def verify_controls(root):
    folder, auto = root/"switch", root/"refocus"
    a, b = read(folder/"legacy"), read(folder/"legacy-again")
    check(a["character"] == b["character"] == "ball" and
          read(folder/"chosen")["character"] == "robot" and
          all(sha(folder/"legacy"/file) == sha(folder/"legacy-again"/file)
              for file in ("scene.png", "id.u32.bin", "depth.f32.bin")) and
          a["hashes"]["scene.png"] == b["hashes"]["scene.png"] != read(folder/"chosen")["hashes"]["scene.png"]
          and a["world_hash"] == b["world_hash"] == read(folder/"chosen")["world_hash"]
          and read(folder/"left")["robot"]["position_m"][0] < -13.46
          and read(folder/"halted")["robot"]["speed_m_s"] == 0
          and read(folder/"rolling")["hashes"]["id.u32.bin"] != b["hashes"]["id.u32.bin"],
          "Character selection changed the draft, stuck key or stationary ball")
    initial = read(auto/"legacy")
    check(initial["camera_pose"] != read(auto/"chosen")["camera_pose"] and
          initial["camera_pose"] == read(auto/"legacy-again")["camera_pose"] and
          initial["hashes"]["scene.png"] == read(auto/"legacy-again")["hashes"]["scene.png"],
          "Automatic robot focus overwrote the ball camera")
    panel = [read(root/"panel-switch"/name) for name in ("chosen", "ball", "restored")]
    check([r["character"] for r in panel] == ["robot", "ball", "robot"] and
          len({revision(r) for r in panel}) == 1 and
          panel[0]["hashes"]["scene.png"] == panel[2]["hashes"]["scene.png"] != panel[1]["hashes"]["scene.png"],
          "Character switch conflicted with the open placement panel")
    speeds = [read(root/name/"sample")["robot"]["speed_m_s"] for name in ("tuned", "standard")]
    check(np.allclose(speeds, [.62, 1.04], atol=.002), "Movement spec ignored")
    return dict(switched=True, speeds=speeds, focus_release=True, placement_panel=True)


def verify_repro(record):
    tick = record["motion_tick"]
    check([row["tick"] for row in record["samples"]] == list(range(tick-30, tick+31))
          and record["robot_inputs"]["ticks"] == tick and record["robot"]["speed_m_s"] > 2., "Missing F9 history")
    check(all(len(frame["feet"]) == 2 and
              all(not f["planted"] or (f["impulse_ns"] > 0 and f["gap_mm"] is not None
                  and np.isfinite(f["gap_mm"])) for f in frame["feet"]) for frame in record["samples"]),
          "Invalid F9 contact")
    gaps = [(abs(foot["gap_mm"]), sample["tick"]) for sample in record["samples"]
            for foot in sample["feet"] if foot["planted"]]
    check(len(gaps) == record["contacts"] > 30 and max(gaps)[0] == record["peak_mm"] < 5
          and (record["peak_mm"], record["peak_tick"]) in gaps, "Missing F9 contact evidence")


def compare_repro(root, commands):
    record = load(root/"repro.json")
    verify_repro(record)
    checks = [e for e in commands if Path(e["command"][0]).name == "robot_tests"
              and Path(e["command"][-1]).name == "repro.json"]
    check(len(checks) == 1 and checks[0]["exit"] == 0 and 0 < checks[0]["ms"] < 5000,
          "Slow or missing F9 CPU replay")
    replay = load(root/"repro-cpu.json")
    check(len(replay["trace"]) == replay["ticks"] == record["motion_tick"]
          and replay["peak_mm"] <= 5, "Truncated or unsupported F9 replay")
    # Future samples intentionally use released keys. Compare the entire
    # recorded half, including the displayed frame, against the mesh oracle.
    for editor, cpu in zip(record["samples"][:31], replay["trace"][-31:], strict=True):
        check(editor["tick"] == cpu["tick"] and editor["position_m"] == cpu["position_m"],
              "F9 controller diverged")
        for a, b in zip(editor["feet"], cpu["feet"], strict=True):
            check(all(a[k] == b[k] for k in ("planted", "plank", "impulse_ns")) and
                  (not a["planted"] or abs(a["gap_mm"]-b["gap_mm"]) < .1),
                  "F9 contact differs from the CPU surface")
    return dict(tick=replay["ticks"], peak_mm=replay["peak_mm"], ms=checks[0]["ms"])


def motion(proof):
    args = (SCENE, *ROBOT, "--views", EXAMPLE/"stride.json")
    gaits = fixed(proof, "gait", EXAMPLE/"gait.json", *args, height=1080, timeout=45)
    preflight(proof, "gait-layout", "--layout", gaits/"layout.json")
    repro = Path(read(gaits)["repro"])
    check(repro.parent == Path("runs") and repro.name.startswith("repro-") and repro.is_file()
          and not repro.is_symlink(), "Missing F9 replay")
    verify_repro(load(repro))
    shutil.move(repro, proof.out/"repro.json")
    save(proof.out/"repro-cpu.json", proof.cpu("robot_tests", ".", proof.out/"repro.json"))
    reproduced = compare_repro(proof.out, proof.events)
    views = []
    for key, x in (("look-left", 412), ("look-right", 1508)):
        # Switch to an identical calibrated front view while the head spring
        # is still turning. The two photographs have the same camera and tick.
        events = [dict(event="click", widget="Play"),
                  dict(event="drag", button=3, points=[[960, 520], [x, 520]]),
                  dict(event="wait", frames=19, capture="orbit"),
                  dict(event="key", key="c", capture="front"),
                  dict(event="click", widget="Stopp")]
        views.append(fixed(proof, key, dict(schema=1, planes=True, events=events), *args,
                           "--fixed-camera", height=1080, timeout=30))
    inspect(proof, "head", views[0]/"front/scene.png", views[1]/"front/scene.png")
    return dict(look=look(*views), gait=gait(gaits), repro=reproduced)


def film(proof):
    script = EXAMPLE/"events.json"
    args = (script, SCENE, *ROBOT, "--views", EXAMPLE/"film.json", "--grass")
    native = proof.out/"film/window.mp4"
    folder = fixed(proof, "film", *args, "--video", native, height=1080, timeout=150)
    fixed(proof, "unmarked", *args, "--no-tracks", height=1080, timeout=150)
    inspect(proof, "trail", folder/"after/scene.png", proof.out/"unmarked/after/scene.png")
    preflight(proof, "film-layout", "--layout", folder/"layout.json")
    # Preserve the original encoder output alongside a smaller review copy.
    run_media(proof, ["ffmpeg", "-v", "error", "-hwaccel", "none", "-i", native, "-an",
                      "-c:v", "libx264", "-threads", "8", "-preset", "medium", "-crf", "22",
                      "-maxrate", "8100k", "-bufsize", "8100k", "-pix_fmt", "yuv420p",
                      "-movflags", "+faststart", proof.out/"window.mp4"])
    return movie(proof.out, Path("."), proof)


def media(command, proof):
    if proof:
        return run_media(proof, command)
    return sp.check_output(command, env=without_display(os.environ), timeout=120)


def recorded_trail(root, replay, proof=None):
    marked = root/"film/after"
    frame = read(marked)["frame"]
    pixels = media(["ffmpeg", "-v", "error", "-hwaccel", "none", "-i", root/"window.mp4",
                    "-vf", f"select=eq(n\\,{frame})", "-frames:v", "1", "-pix_fmt", "rgb24",
                    "-f", "rawvideo", "-"], proof)
    rgb = np.frombuffer(pixels, np.uint8).reshape(1080, 1920, 3)
    return tracks(marked, root/"unmarked/after", replay, rgb)


def gaze_error(shot):
    # Rotate the physical local -Y visor axis using the rendered world
    # quaternion. Compare azimuths because the head only tracks yaw.
    head = shot["robot"]["joints"]["Head"]
    x, y, z, w = head["xyzw"]
    fx, fy = 2*(z*w-x*y), 2*(x*x+z*z)-1
    dx, dy, _ = np.subtract(shot["camera_pose"]["eye_m"], head["position_m"])
    check(np.linalg.norm((dx, dy)) > .2 and np.linalg.norm((fx, fy)) > .8, "Undefined visor axis")
    return math.degrees(abs(math.atan2(fx*dy-fy*dx, fx*dx+fy*dy)))


def movie(root, source, proof=None):
    folder = root/"film"
    native, path = folder/"window.mp4", root/"window.mp4"
    events = rows(folder)
    check([e["input"] for e in events] == load(source/EXAMPLE/"events.json")["events"] and
          all(e["code"] == e["action_code"] == "OK" and e["grass"]["valid"] >= 102000 for e in events),
          "Wrong clip script or population")
    play = next(e["frame"] for e in events if e["playing"])
    check(all(e["motion_tick"] == 2*(e["frame"]-play) for e in events if e["playing"]),
          "Editor clock is not real time")
    shots = {e["input"]["capture"]: e for e in events if "capture" in e["input"]}
    start, end = shots["draft"], shots["restore"]
    check(shots["bridge"]["robot"]["bend_mm"] > 10 and shots["gaze"]["robot"]["position_m"][0] > 4.5
          and shots["gaze"]["robot"]["speed_m_s"] == 0 and not end["playing"]
          and all(start[k] == end[k] for k in ("world_hash", "robot", "hashes", "camera_pose")),
          "No deck crossing or exact Stop")
    turn, gaze = shots["turn"]["robot"], shots["gaze"]["robot"]
    arc = math.degrees(gaze["head_rad"]-turn["head_rad"])
    errors = [gaze_error(shots[key]) for key in ("turn", "gaze")]
    check(arc > 35 and max(errors) < 3 and turn["speed_m_s"] == gaze["speed_m_s"] == 0
          and abs(gaze["yaw_rad"]-turn["yaw_rad"]) < .001, "Head did not follow the camera")
    layout = load(root/"film-layout.json")["layout"]
    frames = load(folder/"layout.json")["frames"]
    check(layout == inspect_layout(folder/"layout.json") and layout["clipped"] == 0 and
          all(f["robot_camera"]["free_fraction"] == 1 and f["robot_camera"]["clearance_m"] >= .2
              for f in frames), "Obstructed robot camera or clipped layout")
    for row in events:
        camera = frames[row["frame"]]["robot_camera"]
        check(camera["camera_pose"] == row["camera_pose"] and camera["tick"] == row["motion_tick"],
              "Camera trace differs from the editor")
    decode = ["ffmpeg", "-v", "error", "-hwaccel", "none", "-i"]
    info = json.loads(media(["ffprobe", "-v", "error", "-count_frames",
                           "-show_streams", "-of", "json", path], proof))["streams"]
    count = layout["frames"]
    check(len(info) == 1 and info[0]["codec_name"] == "h264" and info[0]["avg_frame_rate"] == "30/1"
          and int(info[0]["nb_read_frames"]) == count == read(folder)["presented_frames"]
          and (info[0]["width"], info[0]["height"]) == (1920, 1080) and count == events[-1]["frame"]+1
          and 350 < count < 420 and path.stat().st_size < 15000000, "Invalid H.264 recording")
    data = media([*decode, path, "-vf", "scale=480:270", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], proof)
    frames = np.frombuffer(data, np.uint8).reshape(count, 270, 480, 3)
    timeline = {}
    for key, row in shots.items():
        with Image.open(folder/key/"rgb.png") as original:
            ref = np.asarray(original.convert("RGB").resize((480, 270)), dtype=np.int16)
        mae = float(np.abs(frames[row["frame"]]-ref).mean())
        check(mae < 7, f"Frame {key} does not match the captured editor")
        timeline[key] = dict(frame=row["frame"], tick=row["motion_tick"], rgb_mae=mae)
    active = frames[shots["walk"]["frame"]:shots["far"]["frame"], 45:230, 15:-15].astype(np.int16)
    check((np.abs(np.diff(active, axis=0)).mean(axis=(1, 2, 3)) > .5).mean() > .98,
          "Movement stalled in decoded clip")
    return dict(frames=count, seconds=count/30, fps=30, resolution=[1920, 1080], codec="h264",
                sha256=sha(path), bytes=path.stat().st_size, original_sha256=sha(native),
                decoded=timeline, layout=layout, head_turn_deg=arc, visor_error_deg=errors)


def shift_actor(op):
    return dict(schema=1, id=op, op="place", prefab="jolt-ball", replace_id="ball",
                position_mm=[-12450, -204, 2440])


def feedback(proof, errors):
    # Reposition the existing spawn by 450 mm using the normal revisioned
    # command. Keep the hero camera, sun, imported bytes and tick fixed.
    root = proof.out/"feedback"
    source = draft(root, SCENE)
    command = root/"shift.json"
    save(command, shift_actor("new-spawn"))
    flags = (*ROBOT, "--views", EXAMPLE/"views.json")
    before, initial = proof.capture(source, root/"before", *flags)
    with Editor(proof, root, source, *flags, "--tick", 0) as app:
        busy, elapsed = errors.invoke("rendercheck", "--out", root/"busy", expected=5, code="GPU_BUSY")
        check(elapsed < 2000 and not busy["device"] and not (root/"busy").exists(),
              "GPU lock did not fail fast")
        w = app.window
        w.pointer(100, 32)
        old = app.stable("window-before", lambda p: np.array_equal(initial[AREA], p[AREA]))
        state = app.state()
        check(revision(state) == revision(before) and state["motion_tick"] == 0, "Stale editor")
        start = CLOCK()
        accepted = app.command(command, state["revision"])
        frame = w.wait(lambda p: changed(p, old) > 20000)
        seen = CLOCK()
        w.shortcut("Control_L", "s")
        saved = app.wait(lambda d: not d["dirty"] and d["revision"] > state["revision"])
        w.shortcut("p")
        paused = app.wait(lambda d: d["gpu_paused"])
        after, png = proof.capture(source, root/"after", *flags)
        pixels = changed(frame, old)
        check(revision(saved) == revision(paused) == revision(after) == revision(accepted)
              and after["revision"] == before["revision"]+1 and before["world_hash"] != after["world_hash"]
              and after["tick"] == after["motion_tick"] == 0 and pixels == changed(initial, png)
              and np.array_equal(frame[AREA], png[AREA]), "Revision or decoded PNG differs")
        confirmed = CLOCK()
        Image.fromarray(frame).save(root/"window-after.png")
        save(root/"accepted.json", accepted)
        fingerprint = sha(source)
        app.command(command, state["revision"], 2, "REVISION_CONFLICT")
        check(revision(app.state()) == revision(after) and sha(source) == fingerprint,
              "Rejected revision modified the scene")
    cli = proof.run("worldctl", "apply", SCENE, "--command", command, "--out", root/"cli.json")
    save(root/"cli-revision.json", cli)
    check(revision(cli) == revision(after), "CLI and editor disagree")
    result = dict(before=revision(before), after=revision(after), tick=0, pixels=pixels,
                  monotonic_ns=[start, seen, confirmed], gpu_busy_ms=elapsed, stale_rejected=True,
                  e2e_change_to_window_ms=(seen-start)/1e6, e2e_change_to_png_ms=(confirmed-start)/1e6)
    save(root/"latency.json", result)
    check(result["e2e_change_to_window_ms"] <= 250 and result["e2e_change_to_png_ms"] < 2000,
          "Edit latency budget exceeded")
    return result
