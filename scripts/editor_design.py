"""Cross-check real mouse transactions, isolated transport and keyboard history against worldctl."""
import json
import math
from pathlib import Path
import shutil
import time

import numpy as np

from check_editor_evidence import finish_views
from editor_window import EXAMPLE, Editor, changed, check, exact, revision, save


def position(camera):
    return np.array([camera["eye_m"], camera["target_m"]])


def camera_controls(app, original):
    w = app.window
    w.click(455, 35)
    for button in (3, 2):
        # A coalesced press has new client coordinates but no drag delta yet.
        w.pointer(829, 379)
        time.sleep(.075)
        w.pointer(515, 237, "down", button)
        time.sleep(.10)
        held = app.state()["camera_pose"]
        w.pointer(515, 237, "up", button, True)
        time.sleep(.09)
        check(held == original == app.state()["camera_pose"], "Camera moved before dragging")
    w.drag([(598, 282), (635, 292), (689, 310)], button=3)
    orbit = app.wait(lambda d: d["camera_pose"] != original)["camera_pose"]
    check(orbit["target_m"] == original["target_m"], "Orbit displaced its target")
    w.drag([(558, 320), (608, 297), (620, 280)], button=2)
    pan = app.wait(lambda d: d["camera_pose"]["target_m"] != orbit["target_m"])["camera_pose"]
    # A 62 x 40 px pan translates eye and target by the same world distance.
    distance = math.dist(*position(orbit))
    focus = 270 / math.tan(math.radians(orbit["vertical_fov_deg"])*.5)
    shift = position(pan) - position(orbit)
    check(np.allclose(shift[0], shift[1], atol=1e-5) and
          math.isclose(np.linalg.norm(shift[1]), math.hypot(62, 40)*distance/focus, abs_tol=1e-5),
          "Pan did not follow the drag")
    w.click(611, 310, button=4)
    zoom = app.wait(lambda d: d["camera_pose"] != pan)
    check(math.dist(*position(zoom["camera_pose"])) < distance, "Wheel did not zoom")
    return zoom


def design(proof):
    root = proof.out/"design"
    root.mkdir()
    scene = root/"draft.json"
    initial = EXAMPLE/"scene.json"
    shutil.copyfile(initial, scene)
    replays = []
    transitions = []
    commands = []
    expected = initial

    with Editor(proof, root, scene) as app:
        w = app.window
        w.pointer(106, 35)
        baseline = app.stable("initial")
        first = state = app.state()
        check(not state["playing"] and state["motion_tick"] == 0, "Draft must start frozen")

        def confirm(name, operation):
            nonlocal state, expected
            current = app.wait(lambda d: d["revision"] > state["revision"])
            check(current["revision"] == state["revision"]+1 and not current["brush_preview"]
                  and current["motion_tick"] == 0, f"{name}: gesture committed more than once")
            command = json.loads(current["last_command"])
            check(command["op"] == operation, f"{name}: {command}")
            path = root/f"{name}.command.json"
            save(path, command)
            saved = root/f"{name}.scene.json"
            offline = proof.run("worldctl", "apply", expected, path, "--out", saved,
                                "--if-revision", state["revision"])
            check(revision(current) == revision(offline), "CLI and editor disagree")
            expected, state = saved, current
            commands.append({"name": name, "command": command, "revision": revision(current),
                             "mesh_hashes": offline["mesh_hashes"]})
            w.pointer(106, 35)
            app.wait(lambda d: not d["brush_visible"])
            return app.stable(name)

        def cycle(number, long_run=False):
            draft = app.state()
            check(revision(draft) == revision(state), "Draft drift before play")
            if number % 2:
                w.click(127, 37)
            else:
                w.shortcut("space")
            running = app.wait(lambda d: d["playing"] and d["ball_tick"] > 1)
            check(revision(running) == revision(draft), "Play mutated the draft")
            if long_run:
                if number == 1:
                    app.command(EXAMPLE/"island.json", draft["revision"], 3, "PLAY_ACTIVE")
                    app.wait(lambda d: d["ball_tick"] >= 65)
                    w.shortcut("F9")
                    result = app.wait(lambda d: d["repro"])
                    repro = Path(result["repro"])
                    check(repro.parent == Path("runs") and repro.name.startswith("repro-"),
                          "Unexpected repro destination")
                    repro.replace(root/"repro.json")
                    report = proof.run("ball_tests", "--repro", root/"repro.json")
                    check(report["ms"] < 5000 and "exact_poses=61" in report["stdout"],
                          "Instant CPU repro missing")
                sample = app.wait(lambda d: d["ball_at_300_m"] is not None, timeout=9)
                check(math.dist(sample["ball_at_300_m"], running["ball_position_m"]) > 3 and
                      sample["ball_rotation_xyzw"] != running["ball_rotation_xyzw"],
                      "No actual rolling motion")
                replays.append((expected, sample["ball_at_300_m"]))
            w.shortcut("c")
            camera = app.wait(lambda d: d["camera_pose"] != draft["camera_pose"])
            check(camera["playing"], "Camera cancelled play")
            if number % 2:
                w.shortcut("space")
            else:
                w.click(129, 35)
            restored = app.wait(lambda d: not d["playing"])
            for key in ("world_hash", "revision", "camera_pose", "motion_tick", "dirty",
                        "ball_position_m", "ball_rotation_xyzw", "last_command"):
                check(restored[key] == draft[key], f"{number}: Play/Stop changed {key}")
            check(restored["preview_cycles"] == number, "Missing completed transport cycle")
            transitions.append({"cycle": number, "before": revision(draft), "after": revision(restored),
                                "camera_before": draft["camera_pose"], "during": camera["camera_pose"],
                                "camera_after": restored["camera_pose"], "last_tick": camera["ball_tick"]})
            save(root/"cycles.json", transitions)

        def during_drag():
            pending = app.wait(lambda d: d["brush_preview"] and d["brush_visible"])
            check(revision(pending) == revision(first), "Speculative drag escaped the viewport")
            app.command(EXAMPLE/"island.json", first["revision"], 2, "REVISION_CONFLICT")
            frame = app.stable("preview")
            check(changed(frame, baseline) > 4000, "No live preview")

        w.drag([(472, 308), (484, 304), (498, 302), (513, 299)], before_release=during_drag)
        bank = confirm("bank", "terrain.stroke")
        bank_key = revision(state)[1]
        check(changed(baseline, bank) > 3000 and
              len(commands[-1]["command"]["trail_mm"]) >= 2, "No swept bank")
        cycle(1, True)
        w.click(150, 94)
        app.stable("lake-panel")
        # Excavate just downhill from the stroke, leaving the endpoint above water.
        w.click(530, 305)
        basin = confirm("basin", "lake")
        basin_key = revision(state)[1]
        check(changed(basin, bank) > 1500, "Lake failed to shape terrain")
        cycle(2, True)
        w.shortcut("Control_L", "z")
        undone = confirm("undo-basin", "undo")
        check(exact(bank, undone) and revision(state)[1] == bank_key, "Undo did not restore bank")
        cycle(3, True)
        for index in range(4, 11):
            cycle(index)
        w.shortcut("Control_L", "y")
        redone = confirm("redo-basin", "redo")
        check(exact(redone, basin) and revision(state)[1] == basin_key, "Redo tail lost during Play")
        w.click(161, 133)
        w.click(176, 195)
        app.stable("level-panel")
        w.click(698, 269)
        lowered = confirm("level", "lake.level")
        check(changed(lowered, basin) > 1000 and commands[-1]["command"]["lake_id"] == "pond",
              "Level did not change the selected lake")
        w.shortcut("Control_L", "z")
        check(exact(confirm("undo-level", "undo"), basin), "Water undo lost the basin")
        w.click(65, 94)
        w.click(155, 132)
        w.click(70, 196)
        w.click(83, 244)
        w.click(704, 380)
        down = confirm("lower", "terrain.stroke")
        last = commands[-1]["command"]
        check(last["delta_mm"] < 0 and last["delta_mm"] != -1150 and last["radius_mm"] != 4500
              and changed(basin, down) > 600, "Radius, strength or lowering not active")
        # Cancelling an unfinished drag consumes no ID, revision or undo entry.
        w.pointer(630, 405)
        w.pointer(630, 405, "down")
        app.wait(lambda d: d["brush_preview"])
        w.shortcut("Escape")
        app.wait(lambda d: not d["brush_preview"])
        w.pointer(630, 405, "up", held=True)
        time.sleep(.09)
        w.pointer(106, 35)
        check(exact(app.stable("cancelled", lambda p: exact(p, down)), down) and revision(app.state()) == revision(state),
              "Cancelled preview leaked")
        w.shortcut("Control_L", "s")
        app.wait(lambda d: not d["dirty"])
        disk = proof.run("worldctl", "validate", scene)
        check(revision(disk) == revision(state) and scene.read_bytes() == expected.read_bytes(),
              "Saved commands differ from CLI")
        w.click(532, 37)
        w.click(39, 114)
        app.wait(lambda d: not d["shadows"])
        shadow = app.stable("no-shadows")
        w.click(39, 114)
        w.click(39, 144)
        app.wait(lambda d: not d["gtao"] and d["shadows"])
        ao = app.stable("no-gtao")
        w.shortcut("g")
        app.wait(lambda d: d["gtao"])
        enabled = app.stable("enabled")
        check(changed(shadow, enabled) > 150 and changed(ao, enabled) > 150,
              "Viewport light controls are inactive")
        zoom = camera_controls(app, first["camera_pose"])
        w.click(111, 150)
        presets = Path(str(scene)+".views.json")
        end = time.monotonic()+3
        while not presets.exists() and time.monotonic() < end:
            time.sleep(.025)
        check(presets.exists(), "No persisted cameras")
        app.stable("camera-saved")
        w.click(112, 115)
        app.wait(lambda d: d["camera_pose"] != zoom["camera_pose"])
        w.click(51, 114)
        recalled = app.wait(lambda d: d["camera_pose"] == zoom["camera_pose"])
        check(revision(recalled) == revision(state), "Camera edited scene history")
        save(root/"commands.json", commands)

    with Editor(proof, root/"restarted", scene) as reopened:
        current = reopened.state()
        check(revision(current) == revision(state) and
              np.max(np.abs(position(current["camera_pose"]) - position(zoom["camera_pose"]))) <= .00051,
              "Saved view or world changed across restart")
        reopened.stable("restored")
    # Feed the exact mouse transactions into the 300-tick CPU contact and undo test.
    contacts = root/"contacts"
    contacts.mkdir()
    shutil.copyfile(initial, contacts/"scene.json")
    for name in ("bank", "basin"):
        shutil.copyfile(root/f"{name}.command.json", contacts/f"{name}.json")
    run = proof.run("ball_tests", contacts)
    check("matching_ticks=300" in run["stdout"], "Incomplete mouse trajectory replay")
    save(contacts/"result.json", run)
    # Use one fixed overview and two close views of the landing area for all three states.
    views = root/"finish-views.json"
    shutil.copyfile(EXAMPLE/"finish-views.json", views)
    for path, end in replays:
        report, _ = proof.capture(path, root/(path.stem + "-tick300"),
                                  "--views", views, "--inputs", EXAMPLE/"play.json", tick=300)
        check(report["ball_tick"] == 300 and report["ball_position_m"] == end,
              "Offline Jolt trajectory differs from editor")
    save(root/"endpoints.json", finish_views(root))
    a, b, restored = (p for _, p in replays)
    check(a == restored and math.dist(a, b) >= 1, "Undo must restore the exact first trajectory")
    result = {"cycles": len(transitions), "bank": a, "basin": b, "undo": restored,
              "delta_m": math.dist(a, b), "bank_pixels": changed(bank, baseline),
              "basin_pixels": changed(basin, bank), "level_pixels": changed(lowered, basin),
              "shadow_pixels": changed(shadow, enabled), "gtao_pixels": changed(ao, enabled)}
    save(root/"design.json", result)
    print("Editor trajectories", result, flush=True)
    return result
