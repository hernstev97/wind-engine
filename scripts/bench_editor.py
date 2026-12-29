"""Measure live edits, moving Jolt rendercheck starts and native 1080p gameplay."""
import json
import math
import shutil
import subprocess as sp
import statistics

import numpy as np
from PIL import Image

from bench_capture import p95
from editor_asset import replace
from editor_window import (CLOCK, EXAMPLE, POND, Editor, changed, check, decoded, ms, safe_gpu,
                           save, sha)
from gpu_timing import FOG_P95_LIMIT, partition
from post_budget import P50_LIMIT, P95_LIMIT, post_median
from terrain_pixels import planes
from verify_gpu import Proof as CaptureProof

VIEW_FILE = EXAMPLE/"views.json"
SCENE = EXAMPLE/"scene.json"
INPUTS = EXAMPLE/"play.json"


def motion(report):
    check(report["playing"] and report["ball_id"] == (report["object_ids"]["ball"] | 1 << 31)
          and report["ball_tick"] == report["tick"] == report["motion_tick"]
          and report["displacement_m"] > .05 and report["changed_moving_pixels"] > 150
          and report["motion_sample_ticks"] == 30, "Inactive Jolt motion")


def visible(folder, report, view_file=VIEW_FILE):
    poses = json.loads(view_file.read_text())["views"]
    receipts = []
    for index, (view, pose) in enumerate(zip(report["views"], poses, strict=True)):
        where = folder/f"view-{index}"
        camera = view["camera_pose"]
        eye, target = (np.array(pose[name])/1000 for name in ("eye_mm", "target_mm"))
        check(np.allclose(eye, camera["eye_m"]) and np.allclose(target, camera["target_m"]) and
              camera["vertical_fov_deg"] == pose["vertical_fov_deg"], "Camera drift")
        ids, depth = planes(where)
        keys, counts = np.unique(ids, return_counts=True)
        measured = {str(k): int(n) for k, n in zip(keys, counts) if k}
        check(np.array_equal(ids == 0, depth == 0) and np.isfinite(depth).all()
              and depth[ids != 0].min() > .2 and depth.max() < camera["far_m"]
              and measured == view["visible_pixels"], "Visibility or clearance failure")
        center = np.array(report["ball_position_m"])-eye
        forward = target-eye
        forward /= np.linalg.norm(forward)
        right = np.cross(forward, [0, 0, 1])
        right /= np.linalg.norm(right)
        up = np.cross(right, forward)
        distance = forward @ center
        focus = 270/math.tan(math.radians(pose["vertical_fov_deg"])*.5)
        x, y = round(480+focus*(right @ center)/distance), round(270-focus*(up @ center)/distance)
        check(distance > .7 and 0 <= x < 960 and 0 <= y < 540 and
              ids[y, x] == report["ball_id"] and measured[str(report["ball_id"])] > 300,
              "Projected ball hidden")
        # D32 gives forward depth. Reconstruct the 3D surface point at the
        # actual Vulkan sample-zero location, including off-axis views.
        sx, sy = {1: (.5, .5), 4: (.375, .125)}[report["samples"]]
        ray = forward + right*((x+sx-480)/focus) + up*((270-y-sy)/focus)
        radius = np.linalg.norm(depth[y, x]*ray-center)
        check(abs(radius - .5) <= .005, "Rendered radius differs from Jolt")
        for stem in ("rgb", "albedo", "normal", "roughness", "lighting", "depth", "id"):
            image = decoded(where/f"{stem}.png")
            check(image.shape == (540, 960, 3) and np.ptp(image) > 20, "Empty debug attachment")
        receipts.append({"view": index, "ball_center": [x, y],
                         "ball_pixels": measured[str(report["ball_id"])], "radius_m": float(radius),
                         "files_sha256": {file.name: sha(file) for file in sorted(where.iterdir())}})
    return receipts


def launches(proof):
    runs = CaptureProof(proof.bin, proof.out/"cold", VIEW_FILE)
    scene, play = runs.out/"rolling.json", runs.out/"start.json"
    save(play, json.loads(INPUTS.read_text())["events"][0]["command"])
    proof.run("worldctl", "apply", SCENE, play, "--out", scene)
    # At rest a pair of successive sub-millimetre steps can legitimately
    # cover exactly the same ID samples. Time 30 frames in full motion.
    samples, hashes, revisions = [], set(), set()
    try:
        baseline, _ = runs.capture(scene, runs.out/"before", "--tick", "30", "--validate",
                                   "--verify-motion")
        safe_gpu(baseline)
        motion(baseline)
        visible(runs.out/"before", baseline)
        for tick in range(30, 61):
            folder = runs.out/("warmup" if tick == 30 else f"start-{tick:02}")
            report, wall = runs.capture(scene, folder, "--tick", str(tick), "--verify-motion")
            safe_gpu(report, False)
            motion(report)
            check(report["tick"] == tick and report["hashes"]["binary"] == baseline["hashes"]["binary"]
                  and report["world_hash"] not in revisions and report["device"] == baseline["device"],
                  "Stale scene or wrong build")
            revisions.add(report["world_hash"])
            views = visible(folder, report)
            for view in views:
                for name in ("rgb.png", "id.u32.bin", "depth.f32.bin"):
                    digest = view["files_sha256"][name]
                    check(digest not in hashes, f"Stale {name} in {folder}")
                    hashes.add(digest)
            if tick == 30:
                check(report["hashes"] == baseline["hashes"], "Validation changed the image")
                continue
            samples.append({"tick": tick, "wall_ms": wall, "world_hash": report["world_hash"],
                            "report_sha256": sha(folder/"report.json"),
                            "rgb_sha256": [v["files_sha256"]["rgb.png"] for v in views]})
    finally:
        save(runs.out/"commands.json", runs.events)
    duration = p95([s["wall_ms"] for s in samples])
    save(runs.out/"capture.json", {"samples": samples, "nearest_rank_p95_ms": duration,
                                  "binary_sha256": runs.binaries})
    check(len(samples) == 30 and duration < 2000, "Slow rendercheck starts")
    return duration


def edit_rounds(proof):
    folder = proof.out/"warm"
    folder.mkdir()
    scene = folder/"draft.json"
    scene.write_bytes(SCENE.read_bytes())
    samples = []
    with Editor(proof, folder, scene, "--tick", "0", validate=False) as app:
        w = app.window
        w.shortcut("b")
        w.pointer(111, 32)
        before = app.stable("reference")
        starting = app.state()
        revision = starting["revision"]
        for index in range(30):
            # Each adjacent pair raises a new island and undoes that exact edit.
            command = ({"schema": 1, "op": "undo"} if index % 2 else
                       json.loads((EXAMPLE/"island.json").read_text()))
            command["id"] = f"pass-{index}"
            if not index % 2:
                command["delta_mm"] += index*20
            path = folder/f"{index}.json"
            save(path, command)
            start = CLOCK()
            accepted = app.command(path, revision)
            image = w.wait(lambda p: changed(before, p, POND) > 4000)
            elapsed = ms(start)
            state = app.state()
            check(state["revision"] == accepted["revision"] == revision+1 and
                  state["world_hash"] == accepted["world_hash"] and
                  (state["world_hash"] == starting["world_hash"]) == bool(index % 2)
                  and state["motion_tick"] == 0, "Lost a live edit")
            samples.append({"ms": elapsed, "revision": state["revision"], "hash": state["world_hash"],
                            "pixels": changed(before, image, POND), "bytes": state["vram_used_bytes"]})
            revision, before = state["revision"], image
        check(np.array_equal(before[POND], decoded(folder/"reference.png")[POND]), "Undo drift")
    medians = [statistics.median(s["bytes"] for s in samples[i:i+5]) for i in range(0, 30, 5)]
    result = {"samples": samples, "p95_ms": p95([s["ms"] for s in samples]), "medians": medians,
              "drift_bytes": max(medians)-min(medians)}
    save(folder/"results.json", result)
    check(result["p95_ms"] <= 250 and result["drift_bytes"] <= 64*1024**2 and min(medians) > 0 and
          not all(x < y for x, y in zip(medians, medians[1:])), "Live edit budget exceeded")
    return result["p95_ms"]


def verify_gameplay(report, validated, ao, *, grass=False, actor="ball"):
    safe_gpu(report, validated)
    metrics = report["benchmark"]
    check(report["gtao"] == ao and report["shadows"] and report["samples"] == 4 and
          report["agx"] and report["reflections"] and report["water"] and report["triplanar"] and
          (metrics["width"], metrics["height"]) == (1920, 1080) and metrics["warmup"] == 300 and
          metrics["min_headroom_bytes"] >= 1024**3 and metrics["displacement_m"] > 1 and
          metrics[f"changed_{actor}_pixels"] > 200 and min(metrics[f"{actor}_pixels"]) > 100, "Inactive run")
    if validated:
        check(metrics["frames"] == 0, "Do not time validation")
        return
    check(metrics["moving_frames"] == metrics["frames"] == 1800, "Wrong gameplay length")
    for name in ("gpu", "post", "sim", "prepare", "frame"):
        times = metrics[name+"_ms"]
        rank = 99 if name == "frame" else 95
        check(len(times) == 1800 and min(times) > 0 and all(map(math.isfinite, times)) and
              sorted(times)[18*rank - 1] == metrics[f"{name}_p{rank}_ms"], "Timing mismatch")
    passes = metrics["passes_ms"]
    expected = {"cull", "shadows", "reflection", "water", "scene", "gtao", "composite"}
    if grass:
        expected.update(("grass_cull", "grass_draw"))
    check(set(passes) == expected == set(metrics["passes_p95_ms"]), "Missing GPU timestamp")
    for name, times in passes.items():
        check(len(times) == 1800 and min(times) >= 0 and all(map(math.isfinite, times)) and
              p95(times) == metrics["passes_p95_ms"][name], f"Invalid {name} timings")
    # GI, contacts and fog sit between GTAO and composite. Only GTAO and
    # composite (including bloom, exposure and display) are charged to post.
    gi = np.asarray(metrics["gi_ms"])
    check(gi.shape == (1800,) and np.isfinite(gi).all() and
          (np.all(gi > 0) if report["gi"] else np.all(gi == 0)) and
          p95(gi) == metrics["gi_p95_ms"] <= 1.2, "Invalid or over-budget GI timing")
    contacts = np.asarray(metrics["contact_ms"])
    check(contacts.shape == gi.shape and np.isfinite(contacts).all() and
          (np.all(contacts > 0) if report["contact_shadows"] else np.all(contacts == 0)),
          "Invalid contact timing")
    check(p95(contacts + passes["shadows"]) <= 1.2, "Exceeded combined shadow budget")
    fog = partition(metrics["gpu_ms"], [*passes.values(), gi, contacts], metrics["fog_ms"], report["fog"])
    check(fog == metrics["fog_p95_ms"] <= FOG_P95_LIMIT, f"Invalid or over-budget fog P95: {fog} ms")
    for name, first, second in (("water", "reflection", "water"), ("main_view", "water", "scene"),
                                ("post", "gtao", "composite")):
        times = np.add(passes[first], passes[second])
        if name == "water":
            upload = np.asarray(metrics["field_upload_ms"])
            check(upload.shape == times.shape and np.all((upload >= 0) & (upload <= passes["cull"])),
                  "Invalid water upload subinterval")
            times += upload
        check(p95(times) == metrics[f"{name}_p95_ms"], f"Wrong {name} aggregate")
        if name == "post":
            check(np.array_equal(times, metrics["post_ms"]), "Wrong post-processing series")
    median_ms = post_median(metrics["post_ms"])
    check(median_ms <= P50_LIMIT, f"post P50 {median_ms} > {P50_LIMIT} ms")
    check(metrics["post_p95_ms"] <= P95_LIMIT, f"post P95 {metrics['post_p95_ms']} > {P95_LIMIT} ms")
    check(math.isclose(1000/statistics.mean(metrics["frame_ms"]), metrics["fps"], rel_tol=.01)
          and sum(t > 33.33 for t in metrics["frame_ms"]) == metrics["over_33_ms"] <= 1
          and metrics["fps"] >= 100 and metrics["gpu_p95_ms"] <= 8 and
          metrics["frame_p99_ms"] <= 16.67 and metrics["sim_p95_ms"] <= 3 and
          metrics["prepare_p95_ms"] <= 3, "1080p budget exceeded")
    return median_ms


def gameplay(proof):
    folder = proof.out/"gameplay"
    folder.mkdir()
    rows = []
    for round_index in range(4):
        for ao in (True, False):
            validated = round_index == 0
            args = ["--benchmark", "--inputs", INPUTS, "--tick", 0]
            if validated:
                args.append("--validate")
            if not ao:
                args.append("--no-gtao")
            report = proof.run("rendercheck", "capture", SCENE, *args, timeout=70)
            name = f"{round_index}-{'A' if ao else 'B'}"
            save(folder/f"{name}.json", report)
            median_ms = verify_gameplay(report, validated, ao)
            if not validated:
                item = {key: value for key, value in report["benchmark"].items()
                        if key != "passes_ms" and (not isinstance(value, list) or len(value) < 10)}
                budgets = {"cull": .6, "shadows": 1.1, "scene": 1.8, "water": 1.}
                item["post_p50_ms"] = median_ms
                measured = dict(item["passes_p95_ms"], water=item["water_p95_ms"])
                item["over_pass_budget_ms"] = {key: measured[key]-limit
                                               for key, limit in budgets.items() if measured[key] > limit}
                rows.append(dict(name=name, peak_bytes=report["vram_peak_bytes"], **item))
                print(name, round(item["fps"], 1), "FPS, GPU P95", round(item["gpu_p95_ms"], 3),
                      "ms, passes", item["passes_p95_ms"], flush=True)
    save(folder/"summary.json", rows)
    return rows


def compare_native(proof):
    """Compare native GTAO to the dense reference in the same live 1080p client."""
    root = proof.out/"horizons"
    shaders = root/"shaders"
    shutil.copytree("engine/render_vk/shaders", shaders)
    path = shaders/"gtao.slang"
    original = path.read_bytes()
    dense = original.replace(b"camera.imageHeight >= 1080 ? 2 : 5", b"5").replace(
        b"camera.imageHeight >= 1080 ? 6 : 8", b"8")
    check(dense != original and b"int slices = 5;" in dense and b"int steps = 8;" in dense,
          "Dense reference must use five slices and eight horizon samples per side")
    # Exclude only the top and bottom UI bars. Keep the whole visible landscape.
    area = np.s_[132:972, :]
    with Editor(proof, root, SCENE, "--watch-shader", shaders, "--tick", "0", height=1080) as app:
        app.window.shortcut("b")
        app.window.pointer(685, 35)
        app.wait(lambda d: d["shader_reloads"] == 1)
        native = app.stable("native")[area]
        app.window.shortcut("g")
        app.wait(lambda d: not d["gtao"])
        disabled = app.stable("disabled")[area]
        app.window.shortcut("g")
        app.wait(lambda d: d["gtao"])
        replace(path, dense)
        app.wait(lambda d: d["shader_reloads"] == 2, timeout=15)
        reference = app.stable("reference")[area]
        replace(path, original)
        app.wait(lambda d: d["shader_reloads"] == 3, timeout=15)
        check(np.array_equal(native, app.stable("restored")[area]), "Shader restoration drift")
    for name, pixels in (("current", native), ("dense", reference)):
        Image.fromarray(pixels).save(root/f"{name}.png")
        check(np.any(pixels != disabled, axis=2).sum() > 20000, "Missing full resolution GTAO")
    args = ["python3", "-B", "scripts/inspect_diff.py", str(root/"current.png"), str(root/"dense.png"),
            "--out", str(root/"difference"), "--montage"]
    result = sp.run(args, capture_output=True, text=True, timeout=30)
    proof.events.append({"command": args, "exit": result.returncode})
    check(result.returncode == 0 and json.loads(result.stdout)["mae_rgb8"] < .05,
          "1080p quality regression")
