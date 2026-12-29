"""Measure edited grass revisions and nine timestamp intervals on native 1080p gameplay."""

import json
from pathlib import Path
import statistics

import numpy as np
from PIL import Image

from bench_capture import p95
from bench_editor import motion, verify_gameplay
from bridge_window import draft
from editor_window import (AREA, CLOCK, Editor, changed, check, decoded, ms, revision,
                           safe_gpu, save, sha)
from grass_evidence import audit_roots, read

EXAMPLE = Path("examples/grass")
SCENE = EXAMPLE/"scene.json"
VIEWS = EXAMPLE/"views.json"
FILM = EXAMPLE/"film.json"
PLAY = Path("examples/editor/play.json")
FLAGS = ("--views", VIEWS, "--grass", "--no-crossings")


def edit(proof, name):
    return json.loads(read(proof.out/"edits"/name)["command"])


def feedback(proof):
    root = proof.out/"feedback"
    source = draft(root, SCENE)
    command = root/"new-path.json"
    save(command, edit(proof, "path"))
    baseline, before = proof.capture(source, root/"before", *FLAGS)
    with Editor(proof, root, source, *FLAGS, "--tick", 0) as app:
        w = app.window
        w.pointer(100, 32)
        old = app.stable("window-before", lambda p: np.array_equal(before[AREA], p[AREA]))
        state = app.state()
        check(revision(state) == revision(baseline) and state["motion_tick"] == 0, "Stale draft")
        start = CLOCK()
        accepted = app.command(command, state["revision"])
        frame = w.wait(lambda p: changed(p, old) > 5000)
        presented = CLOCK()
        w.shortcut("Control_L", "s")
        saved = app.wait(lambda d: not d["dirty"] and d["revision"] > state["revision"])
        w.shortcut("p")
        paused = app.wait(lambda d: d["gpu_paused"])
        after, png = proof.capture(source, root/"after", *FLAGS)
        pixels = changed(frame, old)
        check(pixels == changed(before, png) and np.array_equal(frame[AREA], png[AREA]),
              "Window and decoded PNG differ")
        check(revision(accepted) == revision(saved) == revision(paused) == revision(after)
              and after["revision"] == state["revision"]+1 and after["world_hash"] != state["world_hash"]
              and after["tick"] == after["motion_tick"] == 0, "Edit did not reach a new revision")
        confirmed = CLOCK()
        result = {"before": revision(baseline), "after": revision(after), "tick": 0, "pixels": pixels,
                  "monotonic_ns": [start, presented, confirmed],
                  "e2e_change_to_window_ms": (presented-start)/1e6,
                  "e2e_change_to_png_ms": (confirmed-start)/1e6}
        Image.fromarray(frame).save(root/"window-after.png")
        save(root/"accepted.json", accepted)
        fingerprint = sha(source)
        app.command(command, state["revision"], 2, "REVISION_CONFLICT")
        check(revision(app.state()) == revision(after) and sha(source) == fingerprint,
              "Rejected revision modified the scene")
        result["stale_rejected"] = True
        save(root/"latency.json", result)
    check(result["e2e_change_to_window_ms"] <= 250 and result["e2e_change_to_png_ms"] < 2000,
          "Edit latency budget exceeded")
    return result


def warm(proof):
    root = proof.out/"warm"
    source = draft(root, SCENE)
    marks = []
    with Editor(proof, root, source, *FLAGS, "--tick", 0, validate=False) as app:
        w = app.window
        w.pointer(100, 32)
        base = previous = app.stable("window-before")
        initial = state = app.state()
        for index in range(30):
            undo = index % 2 == 1
            kind = ("hill", "pond", "path")[index//2 % 3]
            action = {"schema": 1, "op": "undo"} if undo else edit(proof, kind)
            command = root/f"{index}.json"
            save(command, dict(action, id=f"grass-edit-{index}"))
            start = CLOCK()
            accepted = app.command(command, state["revision"])
            image = w.wait(lambda p: changed(p, previous) > 5000)
            elapsed = ms(start)
            state = app.state()
            check(revision(state) == revision(accepted) and state["revision"] == initial["revision"]+index+1
                  and state["motion_tick"] == 0 and (state["world_hash"] == initial["world_hash"]) == undo
                  and np.array_equal(base[AREA], image[AREA]) == undo, "History drift")
            marks.append(dict(kind=action["op"], ms=elapsed, revision=revision(state),
                              pixels=changed(previous, image), bytes=state["vram_used_bytes"]))
            previous = image
    medians = [statistics.median(s["bytes"] for s in marks[i:i+5]) for i in range(0, 30, 5)]
    duration = p95([s["ms"] for s in marks])
    drift = max(medians)-min(medians)
    save(root/"results.json", dict(samples=marks, p95_ms=duration, median_bytes=medians, drift_bytes=drift))
    check(duration <= 250 and drift <= 64*1024**2 and min(medians) > 0 and
          not all(x < y for x, y in zip(medians, medians[1:])), "Live edit or VRAM budget exceeded")
    return dict(p95_ms=duration, drift_bytes=drift)


def cold(proof):
    root = proof.out/"cold"
    root.mkdir()
    flags = (*FLAGS, "--inputs", PLAY, "--verify-motion")
    control, _ = proof.capture(SCENE, root/"validation", *flags, tick=80)
    samples = []
    hashes, revisions = set(), set()
    for tick in range(80, 111):
        folder = root/("warmup" if tick == 80 else f"frame-{tick}")
        report = proof.run("rendercheck", "capture", SCENE, *flags, "--tick", tick, "--out", folder)
        elapsed = proof.events[-1]["ms"]
        safe_gpu(report, False)
        motion(report)
        check(report == read(folder) and report["hashes"]["binary"] == control["hashes"]["binary"]
              and report["device"] == control["device"] and report["world_hash"] not in revisions,
              "Stale cold launch or wrong build")
        if tick == 80:
            check(report["hashes"] == control["hashes"], "Validation changed a frame")
            continue
        revisions.add(report["world_hash"])
        for index, entry in enumerate(report["views"]):
            view = folder/f"view-{index}"
            audit_roots(view, entry, wind=True)
            for name in ("rgb.png", "grass-id.u32.bin", "depth.f32.bin"):
                digest = sha(view/name)
                check(digest not in hashes, f"Stale {name} in cold launch")
                hashes.add(digest)
        samples.append(dict(tick=tick, wall_ms=elapsed, revision=revision(report),
                            report_sha256=sha(folder/"report.json")))
    duration = p95([s["wall_ms"] for s in samples])
    save(root/"results.json", dict(samples=samples, p95_ms=duration))
    check(len(samples) == 30 and duration < 2000, "Cold process exceeded 2 s")
    return duration


def budgets(report, validated, ao):
    median_ms = verify_gameplay(report, validated, ao, grass=True)
    b = report["benchmark"]
    a, z = b["grass_first"], b["grass_last"]
    bridge = b["bridge"]
    boards = bridge["plank_pixels"]
    check(report["grass_path"] == "indirect" and report["wind"] and report["tracks"] and
          report["transmission"] and min(a["valid"], z["valid"]) >= 100000 and
          min(a["sampled"], z["sampled"]) >= 25000 and z["deflected_1cm"]*10 >= z["untouched"]*9 > 0
          and z["pressed"] > a["pressed"] and len(boards) == 6 and min(map(min, boards)) > 100 and
          bridge["path_pixels"] > 4000 and bridge["min_clearance_m"] > 5 and
          b["route_ticks"] == 600 and b["probe_ticks"] == [1, 600 if validated else 300] and
          bridge["fracture_ticks"] == [0] * (1 if validated else 4), "Inactive meadow, bridge or path")
    if validated:
        return
    x, y, impulses = (np.array(b[key]).reshape(3, 600)
                      for key in ("ball_x_m", "ball_y_m", "ground_impulse_ns"))
    check(np.isfinite([x, y, impulses]).all() and (impulses >= 0).all() and
          (np.count_nonzero(impulses, axis=1) > 400).all() and np.abs(y+10.5).max() < .4 and
          (x[:, 0] < -7).all() and (x[:, 239] > 5).all() and (x[:, 499] < -4).all() and
          all(np.array_equal(a[0], row) for a in (x, y, impulses) for row in a[1:]),
          "Missing or inconsistent repeated terrain contacts in timed frames")
    passes = b["passes_ms"]
    total = np.add(passes["grass_cull"], passes["grass_draw"])
    check(len(b["grass_instances"]) == 1800 and set(b["grass_instances"]) == {a["drawn"]} and
          min(passes["grass_cull"]) > 0 and min(passes["grass_draw"]) > 0 and
          np.array_equal(total, b["grass_ms"]) and p95(total) == b["grass_p95_ms"],
          "Inactive or miscounted indirect draw")
    # Attribute the compute pass to grass. Also bound all upload and
    # classification work together, without double counting it in the total.
    costs = dict(b["passes_p95_ms"], water=b["water_p95_ms"],
                 cull=p95(np.add(passes["cull"], passes["grass_cull"])),
                 grass=b["grass_p95_ms"])
    for key, limit in {"cull": .6, "shadows": 1.1, "scene": 1.8, "water": 1.,
                       "grass": 1.8}.items():
        check(costs[key] <= limit, f"{key} P95 {costs[key]} > {limit} ms")
    check(max(b["frame_ms"]) < 33.33, "Frame exceeded 33.33 ms")
    return {**{k: v for k, v in b.items() if k != "passes_ms" and
               (not isinstance(v, list) or len(v) < 10)}, "frame_max_ms": max(b["frame_ms"]),
            "peak_bytes": report["vram_peak_bytes"], "gtao": ao, "all_cull_p95_ms": costs["cull"],
            "post_p50_ms": median_ms}


def gameplay(proof):
    root = proof.out/"gameplay"
    root.mkdir()
    flags = ["--benchmark", "--inputs", PLAY, "--views", FILM, "--tick", 0, "--grass"]
    samples = []
    for index in range(4):
        for ao in (True, False):
            validated = index == 0
            name = f"{index}-{'A' if ao else 'B'}"
            extra = (["--validate"] if validated else []) + ([] if ao else ["--no-gtao"])
            report = proof.run("rendercheck", "capture", SCENE, *flags, *extra, timeout=70)
            save(root/f"{name}.json", report)
            row = budgets(report, validated, ao)
            if row:
                samples.append(dict(name=name, **row))
                print(name, round(row["fps"], 1), "FPS, grass P95", round(row["grass_p95_ms"], 3),
                      "ms, max frame", round(row["frame_max_ms"], 3), "ms", flush=True)
    save(root/"summary.json", samples)
    return samples
