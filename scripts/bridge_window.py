"""Exercise construction gestures on the regular editor input path."""
import json
from pathlib import Path
import shutil
import subprocess as sp
import time

import numpy as np

from editor_clip import HEIGHT, RATE, WIDTH, record
from editor_window import Editor, changed, check, revision, save, sha

EXAMPLE = Path("examples/bridge")
VIEWS = EXAMPLE / "views.json"
SCENE = EXAMPLE / "scene.json"
START = EXAMPLE / "banks.json"
PLAY = EXAMPLE / "play.json"

# Client coordinates in the 960 x 540 design space, scaled by editor_window.Client.
PATH, PLACE, PLAY_BUTTON = (580, 37), (650, 37), (126, 37)
START_PIN, END_PIN = (336, 260), (906, 260)
ROCK, BALL, BRIDGE = (99, 120), (99, 169), (104, 215)
WATER, CLASH, CLIFF, FREE = (621, 305), (286, 279), (806, 130), (412, 410)
BRIDGE_AREA = np.s_[219:385, 430:835]


def draft(folder, source=START):
    folder.mkdir(parents=True, exist_ok=True)
    file = folder / "draft.json"
    shutil.copyfile(source, file)
    return file


def cursor(tool, result=None):
    return lambda d: (d["cursor"]["tool"] == tool and
                      (result is None or d["cursor"]["result"] == result))


def frozen(app, name):
    state = app.state()
    check(not state["playing"] and state["motion_tick"] == state["tick"] == 0,
          f"{name}: edit evidence requires tick zero")
    frame = app.stable(name)
    current = app.state()
    check(current["cursor"]["clipped"] == 0 and revision(state) == revision(current),
          f"{name}: clipped controls or changing revision")
    return frame


def exercise_ui(proof, rows):
    root = proof.out / f"ui-{rows}"
    with Editor(proof, root, draft(root), "--views", VIEWS, "--tick", "0", height=rows) as app:
        w = app.window
        # Cover multiple presentations even at native 1080p with validation enabled.
        def click(point):
            w.click(*point, delay=.068 if rows == 1080 else .04)

        check(app.state()["revision"] == 5, "Dirty opening scene")
        click(PATH)
        app.wait(cursor("path"))
        click(START_PIN)
        w.pointer(*END_PIN)
        frozen(app, "first")
        click(END_PIN)
        path = app.wait(lambda d: d["revision"] == 6 and d["crossing_count"] == 1)
        frozen(app, "crossing")
        click(PLACE)
        app.wait(cursor("rock"))
        warnings = []
        for label, point in [("UNDERWATER", WATER), ("OVERLAP", CLASH), ("TOO_STEEP", CLIFF)]:
            w.pointer(*point)
            seen = app.wait(cursor("rock", label))
            frozen(app, label.lower())
            click(point)
            denied = app.state()
            check(revision(seen) == revision(denied) == revision(path) and
                  denied["last_command"] == path["last_command"], "Invalid click committed")
            warnings.append(seen["cursor"])
        w.pointer(*FREE)
        app.wait(cursor("rock", "OK"))
        frozen(app, "rock")
        click(BALL)
        w.pointer(*FREE)
        app.wait(cursor("jolt-ball", "OK"))
        frozen(app, "ball")
        click(BRIDGE)
        w.pointer(*FREE)
        app.wait(cursor("timber-bridge", "NO_CROSSING"))
        frozen(app, "dry")
        w.pointer(*WATER)
        valid = app.wait(cursor("timber-bridge", "OK"))
        frozen(app, "bridge")
        click(WATER)
        placed = app.wait(lambda d: d["revision"] == 7 and len(d["bridges"]) == 1)
        frozen(app, "placed")
        command = json.loads(placed["last_command"])
        for pivot, key in [("foot_m", "position_mm"), ("end_m", "end_mm")]:
            error = np.linalg.norm(np.array(valid["cursor"][pivot]) - np.array(command[key])/1000)
            check(error < .001, "Saved bank differs from preview")
        check(placed["fractures"] == 0, "Broken draft")
        # A separate, frozen UI check. Motion is verified by transport() and the clip.
        click(PLAY_BUTTON)
        app.wait(lambda d: d["playing"] and d["ball_tick"] == 0)
        app.stable("play")
        playing = app.state()
        check(playing["cursor"]["clipped"] == 0 and playing["motion_tick"] == 0,
              "Truncated Play status or running UI reference")
        click(PLAY_BUTTON)
        stopped = app.wait(lambda d: not d["playing"])
        check(revision(stopped) == revision(placed), "Frozen Play changed the draft")
        return {"rows": rows, "warnings": warnings, "preview": valid["cursor"],
                "placement": command, "revision": revision(placed), "ui_clipped": placed["cursor"]["clipped"]}


def clip_actions(app, folder, at):
    w = app.window
    check(app.state()["revision"] == 5, "Wrong opening revision")
    at(.20, "Weg", lambda: w.click(*PATH), cursor("path"))
    at(.52, "Anfang", lambda: w.click(*START_PIN), lambda d: d["revision"] == 5)
    at(.78, "Richtung", lambda: w.pointer(*END_PIN), cursor("path"))
    at(1.11, "Wasserquerung", lambda: w.click(*END_PIN),
       lambda d: d["revision"] == 6 and d["crossing_count"] == d["path_count"] == 1)
    route = app.state()
    save(folder / "path.json", json.loads(route["last_command"]))
    at(1.67, "Platzieren", lambda: w.click(*PLACE), cursor("rock"))
    at(1.90, "Wasserwarnung", lambda: w.pointer(*WATER), cursor("rock", "UNDERWATER"))
    at(2.42, "Holzsteg", lambda: w.click(*BRIDGE), cursor("timber-bridge"))
    at(2.68, "Vorschau", lambda: w.pointer(*WATER), cursor("timber-bridge", "OK"))
    at(3.13, "Setzen", lambda: w.click(*WATER),
       lambda d: d["revision"] == 7 and len(d["bridges"]) == 1)
    placed = app.state()
    save(folder / "bridge.json", json.loads(placed["last_command"]))
    at(3.72, "Play", lambda: w.click(*PLAY_BUTTON), lambda d: d["playing"] and d["ball_tick"] > 0)
    at(6.10, "Last", lambda: None, lambda d: d["bend_mm"] > 10 and d["fractures"] == 0)
    at(6.81, "Bruch", lambda: None, lambda d: d["fractures"] == 1)
    at(7.38, "Fall", lambda: None, lambda d: d["bridges"][0]["planks"][0]["position_m"][2] < -.70)
    at(8.35, "Wasser", lambda: None, lambda d: d["ball_tick"] >= 260 and d["fractures"] == 1)
    at(8.62, "Stopp", lambda: w.click(*PLAY_BUTTON),
       lambda d: not d["playing"] and revision(d) == revision(placed) and d["fractures"] == 0)
    at(9.26, "Strg+Z", lambda: w.shortcut("Control_L", "z"),
       lambda d: d["world_hash"] == route["world_hash"] and d["revision"] == 8 and not d["bridges"])


def track_clip(path, count):
    # Re-open the encoded H.264. Follow the orange wood across many columns
    # so the rolling red sphere alone can never satisfy the fall check.
    command = ["ffmpeg", "-v", "error", "-hwaccel", "none", "-i", str(path), "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]
    rows = []
    with sp.Popen(command, stdout=sp.PIPE) as decoder:
        for index in range(count):
            data = decoder.stdout.read(WIDTH * HEIGHT * 3)
            check(len(data) == WIDTH * HEIGHT * 3, "Truncated clip")
            frame = np.frombuffer(data, np.uint8).reshape(HEIGHT, WIDTH, 3)
            r, g, b = frame[378:466, 714:974].astype(np.int16).transpose(2, 0, 1)
            wood = (r - g > 63) & (g - b > 18) & (r > 126) & (b < 145)
            columns = int(np.sum(np.sum(wood, axis=0) >= 3))
            center = float(np.median(np.where(wood)[0]) + 378) if columns > 115 else None
            # The red cap alternates with its pale stripe. The horizontal
            # orange beam is excluded by a separate band in the approach.
            r, g, b = frame[264:386, 325:971].astype(np.int16).transpose(2, 0, 1)
            ball = (r - g > 54) & (r - b > 78) & (r > 175)
            x = float(np.median(np.where(ball)[1]) + 325) if ball.sum() > 135 else None
            rows.append({"frame": index, "plank_columns": columns, "plank_y": center, "ball_x": x})
        check(not decoder.stdout.read(1) and decoder.wait(timeout=10) == 0, "Unexpected frame count")
    return {"decoder": command, "sha256": sha(path), "rows": rows}


def decode_clip(path, receipt):
    tracking = track_clip(path, len(receipt["samples"]))
    rows = tracking["rows"]
    clock = {event["label"]: event["observed_ms"]/1000 for event in receipt["events"]}
    check(all(event["state"]["cursor"]["clipped"] == 0 for event in receipt["events"]),
          "Clipped clip controls")

    def region(start, end):
        return rows[round(start*RATE):round(end*RATE)]

    def plank(start, end):
        return [r["plank_y"] for r in region(start, end) if r["plank_y"] is not None]

    before = plank(clock["Setzen"]+.1, clock["Play"]-.08)
    fall = plank(clock["Bruch"]-.13, clock["Bruch"]+.64)
    restored = plank(clock["Stopp"]+.11, clock["Strg+Z"]-.18)
    undone = plank(clock["Strg+Z"]+.11, 10)
    travel = [r["ball_x"] for r in region(clock["Play"], clock["Bruch"]) if r["ball_x"] is not None]
    check(len(before) >= 4 and len(restored) >= 4 and abs(np.median(before)-np.median(restored)) < 2,
          "The board did not return after Stop")
    check(len(fall) >= 14 and max(fall)-np.median(before) > 24 and len(set(fall)) >= 8,
          "No contiguous, independently visible falling plank")
    check(len(travel) >= 70 and np.ptp(travel) > 300 and not undone, "Missing roll or undo")
    return tracking, {"fall_px": float(max(fall)-np.median(before)), "ball_travel_px": float(np.ptp(travel)),
                      "decoded_frames": len(rows), "fall_frames": len(fall), "mp4_sha256": tracking["sha256"]}


def clip(proof):
    def prepare(_proof, folder):
        return draft(folder), "--views", VIEWS

    # Use a feature-specific name during recording. The general editor's
    # "window" receipt assumes a different shot and a 1.54 s play trigger.
    record(proof, "bridge", 10, prepare, clip_actions)
    file = proof.out / "window.mp4"
    (proof.out / "bridge.mp4").rename(file)
    receipt = json.loads((proof.out / "bridge-recording/receipt.json").read_text())
    check(sha(file) == receipt["sha256"], "Recording changed")
    tracking, result = decode_clip(file, receipt)
    save(proof.out / "decoded.json", tracking)
    save(proof.out / "clip.json", result)
    return result


def transport(proof):
    """Stop must preserve even the uncommitted redo tail, across ten actual failures."""
    root = proof.out/"transport"
    source = draft(root, SCENE)
    rock = EXAMPLE/"rock.json"
    cycles = []
    with Editor(proof, root, source, "--views", VIEWS) as app:
        w = app.window
        w.pointer(*PLAY_BUTTON)
        initial = app.state()
        check(initial["revision"] == 7 and len(initial["bridges"][0]["planks"]) == 6, "Missing setup")
        next_state = app.command(rock, initial["revision"])
        w.shortcut("Control_L", "z")
        first = app.wait(lambda d: d["world_hash"] == initial["world_hash"] and d["revision"] == 9)
        original = frozen(app, "before")
        for index in range(10):
            before = app.state()
            check(revision(before) == revision(first), "History changed across cycles")
            if index % 2:
                w.shortcut("space")
            else:
                w.click(*PLAY_BUTTON)
            running = app.wait(lambda d: d["playing"] and d["ball_tick"] > 1)
            check(revision(running) == revision(before) and running["fractures"] == 0,
                  "Play changed draft or started broken")
            initial_beams = running["bridges"][0]["planks"]
            if index == 0:
                save(root/"during-play.json", dict(json.loads(rock.read_text()), id="during-play"))
                app.command(root/"during-play.json", before["revision"], 3, "PLAY_ACTIVE")
            loaded = app.wait(lambda d: d["bend_mm"] > 28 and d["fractures"] == 0)
            if index == 0:
                app.wait(lambda d: d["ball_tick"] >= 183)
                w.shortcut("F9")
                state = app.wait(lambda d: d["repro"])
                file = Path(state["repro"])
                check(file.parent == Path("runs") and file.name.startswith("repro-"), "Unexpected F9 file")
                file.replace(root / "repro.json")
                replay = proof.run("ball_tests", "--repro", root/"repro.json")
                check("exact_poses=61" in replay["stdout"], "F9 did not reproduce all ticks")
                samples = json.loads((root/"repro.json").read_text())["samples"]
                check(samples[0]["planks"][0]["fracture_tick"] == 0 and
                      samples[-1]["planks"][0]["fracture_tick"] == 195, "F9 missed the transition")
            wet = app.wait(lambda d: d["ball_tick"] >= 228 and d["fractures"] == 1)
            beams = wet["bridges"][0]["planks"]
            b = beams[0]
            check(b["fracture_tick"] == 195 and b["fracture_impulse_ns"] > 5 and
                  b["position_m"][2] < -.70 and b["id"] == (initial_beams[0]["id"] | (1 << 31)),
                  "Missing physical release or moving ID")
            check(loaded["cursor"]["clipped"] == wet["cursor"]["clipped"] == 0,
                  "Truncated load or break status")
            for old, new in zip(initial_beams[1:], beams[1:], strict=True):
                check(new["fracture_tick"] == 0 and
                      all(old[k] == new[k] for k in ("id", "position_m", "rotation_xyzw")),
                      "Another plank moved or broke")
            check(np.linalg.norm(np.subtract(wet["ball_position_m"], before["ball_position_m"])) > 5
                  and before["ball_rotation_xyzw"] != wet["ball_rotation_xyzw"], "No rolling ball")
            w.shortcut("c")
            app.wait(lambda d: d["playing"] and d["camera_pose"] != before["camera_pose"])
            if index % 2:
                w.click(*PLAY_BUTTON)
            else:
                w.shortcut("space")
            after = app.wait(lambda d: not d["playing"] and d["preview_cycles"] == index+1)
            keys = ("revision", "world_hash", "motion_tick", "dirty", "last_command", "camera_pose",
                    "ball_tick", "ball_position_m", "ball_rotation_xyzw", "bridges", "fractures", "bend_mm")
            check(all(after[key] == before[key] for key in keys), "Stop mutated the draft")
            check(np.array_equal(original[BRIDGE_AREA], frozen(app, f"stop-{index+1:02}")[BRIDGE_AREA]),
                  "Restored bridge differs on screen")
            cycles.append({"cycle": index+1, "before": {k: before[k] for k in keys},
                           "after": {k: after[k] for k in keys}, "bend_mm": loaded["bend_mm"],
                           "loaded_tick": loaded["ball_tick"], "wet_tick": wet["ball_tick"],
                           "planks": beams, "ball_position_m": wet["ball_position_m"]})
            save(root/"cycles.json", cycles)
        w.shortcut("Control_L", "y")
        redone = app.wait(lambda d: d["revision"] == 10)
        check(redone["world_hash"] == next_state["world_hash"], "Redo tail lost")
        w.shortcut("Control_L", "z")
        app.wait(lambda d: d["revision"] == 11 and d["world_hash"] == first["world_hash"])
        w.shortcut("Control_L", "z")
        path = app.wait(lambda d: d["revision"] == 12 and not d["bridges"])
        without = frozen(app, "undo-bridge")
        w.shortcut("Control_L", "y")
        restored = app.wait(lambda d: d["revision"] == 13 and d["world_hash"] == first["world_hash"])
        check(changed(original, without, BRIDGE_AREA) > 16000 and
              np.array_equal(frozen(app, "redo-bridge")[BRIDGE_AREA], original[BRIDGE_AREA]),
              "Bridge history did not restore exact geometry")
        save(root/"history.json", {"initial": initial, "queued": next_state, "redone": redone,
                                   "path": path, "restored": restored})
    check(sha(source) == sha(SCENE), "Play or discard rewrote source")
    return {"cycles": len(cycles), "hash_drift": sum(c["before"] != c["after"] for c in cycles),
            "fracture_ticks": [c["planks"][0]["fracture_tick"] for c in cycles],
            "redo_tail": redone["world_hash"]}


def gestures(proof):
    root = proof.out/"authoring"
    source = draft(root)
    expected = START
    steps = []
    with Editor(proof, root, source, "--views", VIEWS, "--tick", "0") as app:
        w = app.window
        last = app.state()

        def accepted(name, op):
            nonlocal expected, last
            item = app.wait(lambda d: d["revision"] > last["revision"])
            check(item["revision"] == last["revision"]+1 and not item["brush_preview"],
                  f"{name}: more than one commit")
            command = json.loads(item["last_command"])
            check(command["op"] == op, f"Wrong command {command}")
            file = root / f"{name}.command.json"
            save(file, command)
            scene = root / f"{name}.scene.json"
            cli = proof.run("worldctl", "apply", expected, file, "--out", scene,
                            "--if-revision", last["revision"])
            check(revision(cli) == revision(item), f"{name}: CLI diverged")
            steps.append({"name": name, "command": command, "revision": revision(item),
                          "mesh_hashes": cli["mesh_hashes"]})
            save(root/"steps.json", steps)
            last, expected = item, scene
            w.pointer(*PLAY_BUTTON)
            return frozen(app, name)

        def history(name, key, target, image):
            w.shortcut("Control_L", key)
            restored = accepted(name, "undo" if key == "z" else "redo")
            check(last["world_hash"] == target["world_hash"] and
                  np.array_equal(restored[75:470, 250:], image[75:470, 250:]), f"{name}: visible drift")

        w.click(*PATH)
        app.wait(cursor("path"))
        w.click(*START_PIN)
        w.click(*END_PIN)
        short = accepted("two", "path")
        two = last
        w.click(933, 199)
        curved = accepted("three", "path")
        three = last
        check(last["path_count"] == 1 and len(steps[-1]["command"]["points_mm"]) == 3 and
              changed(short, curved) > 500, "Control did not extend same path")

        def during_drag():
            pending = app.wait(lambda d: d["brush_preview"])
            check(revision(pending) == revision(three), "Transient edit escaped")
            app.command(EXAMPLE/"rock.json", three["revision"], 2, "REVISION_CONFLICT")
            frame = frozen(app, "during-drag")
            check(changed(curved, frame) > 1000, "Drag has no live viewport preview")

        w.drag([END_PIN, (899, 252), (890, 245), (875, 239)], delay=.12, before_release=during_drag)
        moved = accepted("drag", "path")
        drag = last
        check(changed(curved, moved) > 1000 and last["path_count"] == 1 and
              steps[-1]["command"]["replace_id"] == steps[0]["command"]["id"], "Did not move knot")
        history("undo-drag", "z", three, curved)
        history("redo-drag", "y", drag, moved)
        history("rewind", "z", three, curved)
        history("restore-two", "z", two, short)
        w.click(*PLACE)
        app.wait(cursor("rock"))
        w.pointer(*PLAY_BUTTON)
        reference = frozen(app, "empty")
        for name, point in [("rock", ROCK), ("jolt-ball", BALL), ("timber-bridge", BRIDGE)]:
            w.click(*point)
            target = WATER if name == "timber-bridge" else FREE
            w.pointer(*target)
            valid = app.wait(cursor(name, "OK"))["cursor"]
            frozen(app, f"{name}-preview")
            w.click(*target)
            placed = accepted(name, "place")
            state = last
            command = steps[-1]["command"]
            error = np.linalg.norm(np.array(valid["foot_m"]) - np.array(command["position_mm"])/1000)
            check(error < .001 and changed(reference, placed) > 350, "Floating or invisible placement")
            if name == "jolt-ball":
                check(command["anchor"] == "ground" and command["replace_id"] == "ball" and
                      np.linalg.norm(np.subtract(valid["center_m"], last["ball_position_m"])) < .001,
                      "Saved sphere differs from preview")
            history(f"undo-{name}", "z", two, reference)
            history(f"redo-{name}", "y", state, placed)
            if name != "timber-bridge":
                history(f"clear-{name}", "z", two, reference)
        w.shortcut("Control_L", "s")
        app.wait(lambda d: not d["dirty"])
        check(json.loads(source.read_text()) == json.loads(expected.read_text()), "Save differs from CLI")
        rejected(proof, app, root, source, last)
    return {"steps": len(steps), "revision": revision(last), "saved_sha256": sha(source)}


def rejected(proof, app, root, scene, prior):
    for code, position in [("UNDERWATER", [0, 0, -3360]), ("OVERLAP", [4280, 0, 0]),
                           ("TOO_STEEP", [5618, 3983, 1628]), ("INVALID_ANCHOR", [-3500, -5100, 340])]:
        path = root / f"bad-{code}.json"
        save(path, {"schema": 1, "op": "place", "id": "invalid", "prefab": "rock", "position_mm": position})
        digest = sha(scene)
        cli = proof.run("worldctl", "apply", scene, path, expected=2, code=code)
        editor = app.command(path, prior["revision"], 2, code)
        check(revision(cli) == revision(editor) == revision(prior) and sha(scene) == digest,
              "Rejected placement changed scene")


def first_ball(proof):
    """Cover both creating the first grounded ball and editing an existing one."""
    root = proof.out/"first-ball"
    root.mkdir()
    source = root/"draft.json"
    remove = root/"remove.json"
    save(remove, {"schema": 1, "id": "empty", "op": "undo"})
    empty = proof.run("worldctl", "apply", START, remove, "--out", source)
    with Editor(proof, root, source, "--views", VIEWS, "--tick", "0") as app:
        w = app.window
        w.shortcut("e")
        app.wait(cursor("rock"))
        w.click(*BALL)
        app.wait(cursor("jolt-ball"))
        w.pointer(*PLAY_BUTTON)
        original = frozen(app, "empty")
        w.pointer(*CLASH)
        valid = app.wait(cursor("jolt-ball", "OK"))["cursor"]
        frozen(app, "preview")
        w.click(*CLASH)
        state = app.wait(lambda d: d["revision"] == empty["revision"]+1)
        w.pointer(*PLAY_BUTTON)
        frame = frozen(app, "placed")
        cmd = json.loads(state["last_command"])
        center = np.array(state["ball_position_m"])
        check(cmd["anchor"] == "ground" and "replace_id" not in cmd and
              np.linalg.norm(center - valid["center_m"]) < 1e-6 and
              abs(np.linalg.norm(center - valid["foot_m"]) - .5) < 1e-6 and
              abs(center[0] - valid["foot_m"][0]) > .05 and changed(original, frame) > 1000,
              "Grounded sphere is not tangent to the slope")
        file = root/"place.json"
        save(file, cmd)
        cli = proof.run("worldctl", "apply", source, file, "--out", root/"placed.scene.json")
        check(revision(cli) == revision(state), "New ball differs from CLI")
        w.shortcut("Control_L", "z")
        app.wait(lambda d: d["world_hash"] == empty["world_hash"])
        check(np.array_equal(original[75:470, 250:], frozen(app, "undo")[75:470, 250:]),
              "Stale ball after undo")
        w.shortcut("Control_L", "y")
        app.wait(lambda d: d["world_hash"] == state["world_hash"])
        check(np.array_equal(frame[75:470, 250:], frozen(app, "redo")[75:470, 250:]),
              "New ball changed after redo")
    return {"revision": revision(state), "anchor_m": valid["foot_m"], "center_m": center.tolist()}
