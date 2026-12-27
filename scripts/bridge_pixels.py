"""Read the actual synchronized attachments, independent of the renderer's counters."""
import json
import shutil
import subprocess as sp
import sys

import numpy as np
from PIL import Image

from bench_editor import visible
from bridge_window import EXAMPLE, PLAY, PLAY_BUTTON, SCENE, START, VIEWS, draft, exercise_ui
from editor_asset import replace
from editor_window import CLOCK, Editor, check, decoded, ms, revision, save, sha
from terrain_pixels import CONTROLS, planes, world_z
from verify_gpu import MOVING

FEATURES = ("paths", "crossings", "draw_bridges", "bending")
VIEW = "view-0/rgb.png"
COUNTERS = ("gtao_pixels", "mapped_normal_pixels", "shadow_pixels", "reflected_pixels",
            "wet_pixels", "triplanar_rock_pixels", "water_pixels", "hdr_highlight_pixels")


def files(proof):
    root = proof.out
    path = root / "path.scene.json"
    old = proof.run("worldctl", "validate", START)
    route = proof.run("worldctl", "apply", START, EXAMPLE / "path.json", "--out", path,
                      "--if-revision", old["revision"])
    placed = proof.run("worldctl", "apply", path, EXAMPLE / "bridge.json", "--out",
                       root / "placed.scene.json", "--if-revision", route["revision"])
    check(placed["world_hash"] == proof.run("worldctl", "validate", SCENE)["world_hash"],
          "Example bypasses authoring commands")
    check([old["revision"], route["revision"], placed["revision"]] == [5, 6, 7] and
          len({s["world_hash"] for s in (old, route, placed)}) == 3, "Missing edit")
    save(root / "cli.json", [old, route, placed])
    return path, (old, route, placed)


def geometry(report, folder):
    receipts = visible(folder, report, VIEWS)
    poses = json.loads(VIEWS.read_text())["views"]
    check(all(report[key] for key in (*CONTROLS, *FEATURES)) and report["samples"] == 4 and
          report["sun_elevation_deg"] == 25, "Inactive features")
    check(report["path_id"] == 3 and report["crossing_id"] == 4, "Unexpected terrain IDs")
    beams = report["bridges"][0]["planks"] if report["bridges"] else []
    if beams:
        check(len(beams) == len({b["id"] & ~MOVING for b in beams}) == 6 and
              [i for i, b in enumerate(beams) if b["id"] & MOVING] == ([0] if report["fractures"] else []),
              "Missing or unexpected moving plank")
    for i, (view, receipt, camera) in enumerate(zip(report["views"], receipts, poses, strict=True)):
        ids, depth = planes(folder / f"view-{i}")
        check(all(view[key] > 0 for key in COUNTERS), f"Inactive effect in {folder}, view {i}")
        active = {str(n): int(np.count_nonzero(ids == n)) for n in
                  [3, 4, report["ball_id"], *(beam["id"] for beam in beams)]}
        if report["path_count"]:
            check(active["3"] > 4000 and active["4"] > 250, "Hidden path or crossing")
            z = world_z(camera, depth, report["samples"])[ids == 4]
            check(np.max(np.abs(z + .96)) < .007, "Crossing marker off the water plane")
            receipt["marker_depth_error_mm"] = float(np.max(np.abs(z + .96))*1000)
        else:
            check(active["3"] == active["4"] == 0, "Stale geometry before path edit")
        receipt["active_pixels"] = active
        for beam in beams:
            mask = ids == beam["id"]
            check(mask.sum() > 425 and np.all(depth[mask] > 0), f"Plank {beam['id']} occluded")
    return receipts


def preflight(proof):
    root = proof.out
    start = CLOCK()
    path, cli = files(proof)
    result = {"source_sha256": {file.name: sha(file) for file in
                                (START, SCENE, VIEWS, PLAY, EXAMPLE/"path.json", EXAMPLE/"bridge.json")}}
    for name, file, state in zip(("before", "route", "after"), (START, path, SCENE), cli, strict=True):
        report, _ = proof.capture(file, root / name, "--views", VIEWS)
        check(revision(state) == revision(report) and report["tick"] == report["motion_tick"] == 0
              and not report["playing"], "Only stopped, tick-zero edits are admissible")
        result[name] = {"revision": revision(report), "views": geometry(report, root / name)}
    # These are time samples of Play for independent depth/ID diagnostics.
    # They never serve as before/after images of an edit.
    tracks = []
    for name, tick in [("load", 194), ("fall", 219), ("water", 280)]:
        folder = root / "motion" / name
        folder.parent.mkdir(exist_ok=True)
        report, _ = proof.capture(SCENE, folder, "--views", VIEWS, "--inputs", PLAY,
                                  "--verify-motion", tick=tick)
        check(report["playing"] and report["ball_tick"] == tick and report["motion_sample_ticks"] == 30
              and report["changed_moving_pixels"] > 150, "Frozen Play diagnostics")
        result[name] = {"tick": tick, "views": geometry(report, folder)}
        beams = report["bridges"][0]["planks"]
        check(report["fractures"] == int(tick >= 195) and
              all(not plank["fracture_tick"] for plank in beams[1:]), "Unexpected failure count")
        tracks.append(beams)
    for i in range(1, 6):
        check(all(tracks[0][i][key] == later[i][key] for later in tracks[1:]
                  for key in ("position_m", "rotation_xyzw", "id")), "Reinforced plank moved")
    load, fall, wet = [track[0] for track in tracks]
    check(load["deflection_m"] > .03 and fall["fracture_tick"] == wet["fracture_tick"] == 195
          and fall["fracture_impulse_ns"] > 5 and load["position_m"][2]-fall["position_m"][2] > .60
          and abs(wet["position_m"][2] + .96) < .20, "Missing bending or fall")
    result["weak_plank"] = [load, fall, wet]
    result["windows"] = [exercise_ui(proof, rows) for rows in (540, 720, 1080)]
    result["elapsed_ms"] = ms(start)
    save(root / "preflight.json", result)
    print(f"Preflight {result['elapsed_ms']:.0f} ms, all three views and UI sizes", flush=True)
    check(result["elapsed_ms"] <= 30000, "Preflight exceeded 30 seconds")
    return result


def compare(proof, name, on, off, expected_ids, minimum):
    base = json.loads((on / "report.json").read_text())
    control = json.loads((off / "report.json").read_text())
    check(revision(base) == revision(control) and base["tick"] == control["tick"] and
          base["camera_pose"] == control["camera_pose"] and base["hashes"]["binary"] == control["hashes"]["binary"],
          f"Unmatched control {name}")
    measured = []
    for index in range(3):
        live = on / f"view-{index}"
        muted = off / f"view-{index}"
        a, za = planes(live)
        b, zb = planes(muted)
        area = np.isin(a, expected_ids)
        image = np.max(np.abs(decoded(live/"rgb.png").astype(np.int16)-decoded(muted/"rgb.png")), axis=2)
        pixels = int(np.sum((image > 5) & area))
        delta = int(np.sum((np.abs(za-zb) > .0003) & area))
        check(pixels >= minimum and delta > 0, f"{name}: no local coverage at view {index}")
        if name != "bend":
            check(not np.any(np.isin(b, expected_ids)), f"{name}: inactive control still drawn")
        else:
            check(base["bridges"] == control["bridges"], "Bending control changed physics")
        row = {"pixels": pixels, "depth_changes": delta, "area": int(area.sum())}
        if name == "strip":
            # Compare the same MSAA sample to bare terrain. The depth
            # bias applies only to the clip coordinate, in front of land.
            camera = json.loads(VIEWS.read_text())["views"][index]
            ground = area & (b == 1)
            height = (world_z(camera, za, 4)-world_z(camera, zb, 4))[ground] * 1000
            check(ground.sum() >= .999 * area.sum() and height.min() > 0 and height.max() < 2,
                  "Path detached from terrain or fighting its depth")
            row["max_depth_bias_mm"] = float(height.max())
        measured.append(row)
    folder = proof.out / "diff" / name
    cmd = [sys.executable, "-B", "scripts/inspect_diff.py", on / VIEW, off / VIEW,
           "--out", folder, "--montage", "--max-peak", "0"]
    run = sp.run(cmd, check=False, capture_output=True, text=True, timeout=30)
    proof.events.append({"command": list(map(str,cmd)), "exit": run.returncode})
    check(run.returncode == 3 and json.loads(run.stdout)["code"] == "DIFFERENCE",
          f"{name}: difference detector accepted disabled effect")
    return measured


def controls(proof):
    root = proof.out
    active = json.loads((root / "after/report.json").read_text())
    plank_ids = [p["id"] for p in active["bridges"][0]["planks"]]
    result = {}
    for name, flag, ids, minimum in [("strip", "--no-path", [3], 3500),
                                      ("mark", "--no-crossings", [4], 150),
                                      ("deck", "--no-bridge", plank_ids, 6000),
                                      ("bend", "--no-bending", [plank_ids[0]], 60)]:
        bending = name == "bend"
        on = root / ("motion/load" if bending else "after")
        off = root / ("motion/no-bend" if bending else f"no-{name}")
        args = ["--inputs", PLAY, "--verify-motion"] if bending else []
        proof.capture(SCENE, off, "--views", VIEWS, flag, *args, tick=194 if bending else 0)
        result[name] = compare(proof, name, on, off, ids, minimum)
        try:
            compare(proof, name+"-stale", on, on, ids, minimum)
        except RuntimeError as error:
            check("no local coverage" in str(error), "Stale image rejected for wrong reason")
            result[name+"-stale"] = str(error)
        else:
            raise RuntimeError(f"Stale {name} accepted")
    save(root / "contributions.json", result)
    return result


def native_quality(proof):
    """Compare native GTAO to a full five-slice, eight-step reference at the same tick."""
    root = proof.out/"horizons"
    source = draft(root, SCENE)
    shaders = root/"shaders"
    shutil.copytree("engine/render_vk/shaders", shaders)
    file = shaders/"gtao.slang"
    current = file.read_bytes()
    dense = current.replace(b"camera.imageHeight >= 1080 ? 2 : 5", b"5").replace(
        b"camera.imageHeight >= 1080 ? 6 : 8", b"8")
    check(b"int steps = 8;" in dense and b"int slices = 5;" in dense, "Missing reference")
    # Keep every scene pixel between the toolbar and the status bar.
    area = np.s_[132:972, :]
    with Editor(proof, root, source, "--views", VIEWS, "--watch-shader", shaders,
                "--tick", "0", height=1080) as app:
        app.window.pointer(*PLAY_BUTTON)
        initial = app.wait(lambda d: d["shader_reloads"] == 1 and d["gtao"])
        native = app.stable("native")[area]
        app.window.shortcut("g")
        app.wait(lambda d: not d["gtao"])
        disabled = app.stable("disabled")[area]
        app.window.shortcut("g")
        app.wait(lambda d: d["gtao"])
        replace(file, dense)
        app.wait(lambda d: d["shader_reloads"] == 2, timeout=15)
        reference = app.stable("reference")[area]
        replace(file, current)
        restored = app.wait(lambda d: d["shader_reloads"] == 3, timeout=15)
        check(np.array_equal(native, app.stable("restored")[area]) and
              revision(initial) == revision(restored) and restored["motion_tick"] == 0,
              "Restoration drift")
    for label, pixels in (("current", native), ("dense", reference)):
        Image.fromarray(pixels).save(root/f"{label}.png")
        check(np.any(pixels != disabled, axis=2).sum() > 20000, "Inactive native GTAO")
    args = [sys.executable, "-B", "scripts/inspect_diff.py", root/"current.png", root/"dense.png",
            "--out", root/"difference", "--montage"]
    result = sp.run(args, capture_output=True, text=True, timeout=30)
    proof.events.append({"command": list(map(str, args)), "exit": result.returncode})
    report = json.loads(result.stdout)
    check(result.returncode == 0 and report["mae_rgb8"] < .05, "Native quality regression")
    return report["mae_rgb8"]
