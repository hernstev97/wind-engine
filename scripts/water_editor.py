"""Native editor edits, matched comparison cameras and decoded fixed-clock footage."""

import json
import subprocess as sp

import numpy as np
from PIL import Image

from bridge_window import draft
from editor_window import (AREA, CLOCK, Editor, changed, check, decoded, revision, save, sha)
from verify_grass import inspect, same_scene
from verify_headless import fixed, preflight
from water_pixels import EXAMPLE, PLANAR, SCENE, SUNK, View, plane, read, submerged

BRUSH = ("--views", EXAMPLE/"brush.json", "--grass")
BANK = EXAMPLE/"bank.json"


def rows(folder):
    return [json.loads(line) for line in (folder/"events.jsonl").read_text().splitlines()]


def parity(proof, name, scene, script, flags, height=540):
    steps = json.loads(script.read_text())
    folder = fixed(proof, name, script, scene, *flags, "--water-probe", height=height, timeout=90)
    gate = preflight(proof, name+"-layout", "--layout", folder/"layout.json")
    rgb = fixed(proof, name+"-rgb", dict(steps, planes=False), scene, *flags, height=height, timeout=90)
    check(sha(folder/"layout.json") == sha(rgb/"layout.json"), "Readback moved the UI")
    matched = []
    check([e["input"] for e in rows(folder)] == steps["events"], "Missing input receipts")
    for event in steps["events"]:
        if capture := event.get("capture"):
            actual, control = folder/capture, rgb/capture
            check(sha(actual/"rgb.png") == sha(control/"rgb.png") and
                  (actual/"water-optics.u32.bin").is_file() and not (control/"id.u32.bin").exists(),
                  f"RGB parity failure at {actual}")
            matched.append(capture)
    return dict(layout=gate["layout"], byte_identical_rgb=matched)


def edits(proof):
    result = parity(proof, "edits", BANK, EXAMPLE/"edits.json", BRUSH)
    root = proof.out/"edits"
    before = root/"before"
    shape = (540, 960)
    ids = plane(before, "id", shape)
    result["original_water"] = int((ids == 2).sum())
    baseline = decoded(before/"wetness.png")[:, :, 0]
    for name in ("large", "small", "island"):
        active, undo, redo = root/name, root/(name+"Undo"), root/(name+"Redo")
        for a, b in ((before, undo), (active, redo)):
            same_scene(a, b)
            for file in ("opaque-depth.f32.bin", "opaque-id.u32.bin", "water-optics.u32.bin", "wetness.png"):
                check(sha(a/file) == sha(b/file), f"Stale {file} after {name}")
        a, b, c = map(read, (active, undo, redo))
        check(a["revision"]+1 == b["revision"] == c["revision"]-1 and
              a["world_hash"] == c["world_hash"] != b["world_hash"] == read(before)["world_hash"],
              "Undo/redo did not restore the authored world")
        pixels = plane(active, "id", shape)
        water = int((pixels == 2).sum())
        wet = decoded(active/"wetness.png")[:, :, 0]
        changed_wet = int((wet != baseline).sum())
        check(changed_wet > 500 and not wet[pixels != 1].any(),
              "Stale bank or wetness outside terrain")
        if name == "island":
            raised = (ids == 2) & (pixels == 1)
            y, x = np.nonzero(raised)
            check(len(x) > 2000 and (pixels[y.min()-4:y.max()+5, x.min()-4:x.max()+5] == 2).any(),
                  "Missing raised land")
            # Four cardinal transects must return to water before reaching the outer bank.
            cx, cy = int(x.mean()), int(y.mean())
            check(pixels[cy, cx] == 1 and all(pixels[cy+dy, cx+dx] == 2 for dx, dy in
                  ((0, -70), (0, 70), (70, 0), (-70, 0))), "Island touches the mainland")
        elif name == "large":
            check(water > result["original_water"]+25000, "Rising lake did not expand")
        else:
            check(water < result["original_water"]-20000, "Lower lake did not recede")
        result[name] = dict(water=water, wet_change=changed_wet, revisions=[r["revision"] for r in (a, b, c)],
                            changed=inspect(proof, name, before/"scene.png", active/"scene.png"))
    same_scene(root/"island", root/"stop")
    for filename in ("opaque-depth.f32.bin", "opaque-id.u32.bin", "water-optics.u32.bin", "wetness.png"):
        check(sha(root/"island"/filename) == sha(root/"stop"/filename), "Stale water after stop")
    grass = read(root/"play")["grass"]
    roots = plane(root/"play", "grass-id", shape)
    check(grass["valid"] >= 100000 and grass["sampled"] == len(np.unique(roots))-1 and
          grass["deflected_1cm"] >= .9*grass["untouched"] > 3000 and grass["pressed"] > 0,
          "Inactive visible meadow during Play")
    result["grass"] = grass
    brush = root/"brush"
    for file in ("id.u32.bin", "depth.f32.bin", "water-optics.u32.bin"):
        check(sha(before/file) == sha(brush/file), "Paint indicator changed scene geometry")
    marks = (decoded(before/"scene.png") != decoded(brush/"scene.png")).any(2)
    result["ring_pixels"] = int((marks & (ids == 2)).sum())
    check(result["ring_pixels"] > 200, "Missing ring on water")
    return result


def feedback(proof):
    root = proof.out/"feedback"
    source = draft(root, BANK)
    command = root/"island.json"
    save(command, json.loads(read(proof.out/"edits/raise")["command"]))
    baseline, before = proof.capture(source, root/"before", *BRUSH)
    with Editor(proof, root, source, *BRUSH, "--tick", 0) as app:
        w = app.window
        w.pointer(100, 32)
        w.shortcut("b")
        old = app.stable("window-before", lambda p: np.array_equal(before[AREA], p[AREA]))
        state = app.state()
        check(revision(state) == revision(baseline) and state["motion_tick"] == 0, "Stale editor")
        start = CLOCK()
        accepted = app.command(command, state["revision"])
        frame = w.wait(lambda p: changed(p, old) > 5000)
        seen = CLOCK()
        w.shortcut("Control_L", "s")
        saved = app.wait(lambda d: not d["dirty"] and d["revision"] > state["revision"])
        w.shortcut("p")
        paused = app.wait(lambda d: d["gpu_paused"])
        after, png = proof.capture(source, root/"after", *BRUSH)
        check(revision(saved) == revision(paused) == revision(after) == revision(accepted)
              and after["revision"] == state["revision"]+1 and state["world_hash"] != after["world_hash"]
              and np.array_equal(frame[AREA], png[AREA]) and changed(frame, old) == changed(before, png),
              "Revision or decoded PNG differs from the native editor")
        confirmed = CLOCK()
        Image.fromarray(frame).save(root/"window-after.png")
        save(root/"accepted.json", accepted)
        fingerprint = sha(source)
        app.command(command, state["revision"], 2, "REVISION_CONFLICT")
        check(revision(app.state()) == revision(after) and sha(source) == fingerprint,
              "Rejected revision modified the scene")
    result = {"before": revision(baseline), "after": revision(after), "tick": 0,
              "pixels": changed(frame, old), "stale_rejected": True,
              "monotonic_ns": [start, seen, confirmed],
              "e2e_change_to_window_ms": (seen-start)/1e6,
              "e2e_change_to_png_ms": (confirmed-start)/1e6}
    save(root/"latency.json", result)
    check(result["e2e_change_to_window_ms"] <= 250 and result["e2e_change_to_png_ms"] < 2000,
          "Edit latency budget exceeded")
    return result


def run_media(proof, command):
    cmd = list(map(str, command))
    data = sp.run(cmd, check=True, stdout=sp.PIPE, env=proof.env, timeout=120)
    proof.events.append({"command": cmd, "exit": data.returncode})
    return data.stdout


def clip(proof):
    folder = proof.out/"film"
    native = folder/"window.mp4"
    fixed(proof, "film", EXAMPLE/"events.json", SCENE, "--views", EXAMPLE/"film.json",
          *SUNK, "--water-probe", "--video", native, height=1080, timeout=120)
    layout = preflight(proof, "film-layout", "--layout", folder/"layout.json")["layout"]
    events = rows(folder)
    check([e["input"] for e in events] == json.loads((EXAMPLE/"events.json").read_text())["events"]
          and all(e["code"] == e["action_code"] == "OK" and e["grass"]["valid"] >= 100000
                  and e["motion_tick"] == 2*(e["frame"]-6) for e in events),
          "Wrong input, grass population or playback clock")
    shots = {e["input"]["capture"]: e for e in events if "capture" in e["input"]}
    start, roll, fracture = (shots[k] for k in ("start", "roll", "fracture"))
    steep, grazing = shots["steep"], shots["grazing"]
    check(roll["ball_position_m"][0]-start["ball_position_m"][0] > 1 and
          not shots["loaded"]["fractures"] and fracture["fracture_ticks"] == [147] and
          shots["fall"]["released_planks"][0]["position_m"][2] <
          fracture["released_planks"][0]["position_m"][2]-.3, "Missing fall")
    depths = submerged(steep["released_planks"][0], steep["ball_position_m"])
    top = View(folder/"steep", steep["camera_pose"])
    flat = View(folder/"grazing", grazing["camera_pose"])
    report = read(folder)
    board = report["bridges"][0]["planks"][0]["id"]
    samples = [int(((top.opaque == obj) & top.water).sum()) for obj in (report["ball_id"], board)]
    check(min(samples) > 35000 and np.median(top.F[top.water]) < .03 and
          np.median(flat.F[flat.water]) > .12 and flat.flag(PLANAR).sum() > 100000,
          "Missing submerged silhouettes or grazing environment in the movie")
    # Keep the original editor bitstream. Make a smaller 1080p review copy
    # without changing frame cadence, resolution, crop or order.
    path = proof.out/"window.mp4"
    decode = ["ffmpeg", "-v", "error", "-hwaccel", "none", "-i"]
    run_media(proof, [*decode, native, "-an", "-c:v", "libx264", "-preset", "fast",
                      "-crf", "20", "-pix_fmt", "yuv420p", "-movflags", "+faststart", path])
    info = json.loads(run_media(proof, ["ffprobe", "-v", "error", "-count_frames",
                                        "-show_streams", "-of", "json", path]))["streams"]
    count = layout["frames"]
    check(len(info) == 1 and info[0]["codec_name"] == "h264" and info[0]["avg_frame_rate"] == "30/1"
          and int(info[0]["nb_read_frames"]) == count == report["presented_frames"] == events[-1]["frame"]+1
          and (info[0]["width"], info[0]["height"]) == (1920, 1080) and 240 <= count <= 300
          and path.stat().st_size < 15000000, "Invalid H.264 recording")
    data = run_media(proof, [*decode, path, "-vf", "scale=480:270", "-f", "rawvideo",
                             "-pix_fmt", "rgb24", "-"])
    frames = np.frombuffer(data, np.uint8).reshape(count, 270, 480, 3)
    timeline = {}
    for key, row in shots.items():
        with Image.open(folder/key/"rgb.png") as original:
            ref = np.asarray(original.convert("RGB").resize((480, 270)), dtype=np.int16)
        mae = float(np.abs(frames[row["frame"]]-ref).mean())
        check(mae < 5, f"Frame {key} does not match the captured editor")
        timeline[key] = dict(frame=row["frame"], tick=row["motion_tick"], rgb_mae=mae)
    a, b = shots["sunk"]["frame"], grazing["frame"]
    pan = frames[a:b, 45:230, 15:-15].astype(np.int16)
    varying = int((np.abs(np.diff(pan, axis=0)).mean(axis=(1, 2, 3)) > 1).sum())
    check(varying > 60, "Stalled camera in the decoded orbit")
    return dict(frames=count, seconds=count/30, fps=30, resolution=[1920, 1080], codec="h264",
                sha256=sha(path), bytes=path.stat().st_size, original_sha256=sha(native),
                decoded=timeline, pan_changes=varying, underwater_pixels=samples, top_depth_m=depths)


def glints(proof):
    """The same five-second view of the sun glitter with and without wind."""
    result = {}
    for key, flags in (("gust-film", ()), ("calm-film", ("--no-wind",))):
        movie = proof.out/key/"window.mp4"
        folder = fixed(proof, key, EXAMPLE/"breeze.json", SCENE, "--views", EXAMPLE/"optics.json",
                       *SUNK, "--no-contact-waves", *flags, "--video", movie, height=1080, timeout=120)
        events = rows(folder)
        check(events[2]["camera_pose"] == events[3]["camera_pose"] and
              events[2]["motion_tick"] == 244 and events[3]["motion_tick"] == 276 and
              read(folder)["wind"] == (not flags), "Unexpected glint camera, wind state or clock")
        count = preflight(proof, key+"-layout", "--layout", folder/"layout.json")["layout"]["frames"]
        info = json.loads(run_media(proof, ["ffprobe", "-v", "error", "-count_frames",
                                            "-show_streams", "-of", "json", movie]))["streams"]
        check(len(info) == 1 and info[0]["codec_name"] == "h264" and info[0]["avg_frame_rate"] == "30/1"
              and int(info[0]["nb_read_frames"]) == count == 150 and
              (info[0]["width"], info[0]["height"]) == (1920, 1080), "Glint movie format or length")
        frames = run_media(proof, ["ffmpeg", "-v", "error", "-hwaccel", "none", "-i", movie,
                                   "-vf", "scale=480:270", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"])
        samples = np.frombuffer(frames, np.uint8).reshape(count, 270, 480, 3)
        # Sample only visible lake interiors, away from moving geometry, bank and UI.
        region = samples[60:, 105:204, 160:305].astype(np.int16)
        mae = np.abs(np.diff(region, axis=0)).mean(axis=(1, 2, 3))
        images, water = [], []
        for name in ("early", "late"):
            water.append(plane(folder/name, "id", (1080, 1920)) == 2)
            images.append(decoded(folder/name/"scene.png"))
        mask = water[0] & water[1]
        pixels = int(((images[0] != images[1]).any(2) & mask).sum())
        check(mask[420:816, 640:1220].all() and
              ((not flags and pixels > 800000 and np.quantile(mae, .05) > 2) or
               (flags and pixels == 0 and np.quantile(mae, .95) < .5)),
              "Frozen glitter or motion in calm water")
        result[key] = dict(changed_water=pixels, frames=count, median_rgb_step=float(np.median(mae)),
                           sha256=sha(movie))
    return result
