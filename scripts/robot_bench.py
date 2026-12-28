"""Measure robot camera shots, warm edits and moving native 1080p gameplay."""

import statistics

import numpy as np

from bench_capture import p95
from bench_editor import verify_gameplay
from bridge_window import draft
from check_water_evidence import intervals
from editor_window import AREA, CLOCK, Editor, changed, check, ms, revision, safe_gpu, save, sha
from grass_evidence import read
from robot_editor import shift_actor
from robot_evidence import EXAMPLE, PLAY, ROBOT, SCENE, load

FULL = (*ROBOT, *PLAY, "--views", EXAMPLE/"benchmark.json", "--grass")


def warm(proof):
    root = proof.out/"warm"
    source = draft(root, SCENE)
    marks = []
    with Editor(proof, root, source, *ROBOT, "--views", EXAMPLE/"views.json", "--grass",
                "--tick", 0, validate=False) as app:
        w = app.window
        w.pointer(100, 32)
        original = previous = app.stable("window-before")
        initial = state = app.state()
        for index in range(30):
            undo = index % 2 == 1
            name = f"spawn-{index}"
            action = dict(schema=1, id=name, op="undo") if undo else shift_actor(name)
            command = root/f"{index}.json"
            save(command, action)
            start = CLOCK()
            accepted = app.command(command, state["revision"])
            image = w.wait(lambda p: changed(p, previous) > 20000)
            elapsed = ms(start)
            state = app.state()
            check(revision(state) == revision(accepted) and state["revision"] == initial["revision"]+index+1
                  and state["motion_tick"] == 0 and (state["world_hash"] == initial["world_hash"]) == undo
                  and np.array_equal(original[AREA], image[AREA]) == undo, "History drift")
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
    flags = (*ROBOT, *PLAY, "--views", EXAMPLE/"bridge.json", "--grass", "--verify-motion")
    control, _ = proof.capture(SCENE, root/"validation", *flags, tick=380)
    samples, hashes, revisions = [], set(), set()
    for tick in range(380, 411):
        folder = root/("warmup" if tick == 380 else f"frame-{tick}")
        report = proof.run("rendercheck", "capture", SCENE, *flags, "--tick", tick, "--out", folder)
        elapsed = proof.events[-1]["ms"]
        safe_gpu(report, False)
        check(report == read(folder) and report["hashes"]["binary"] == control["hashes"]["binary"]
              and report["device"] == control["device"] and report["world_hash"] not in revisions
              and report["motion_tick"] == report["robot"]["tick"] == tick
              and report["motion_sample_ticks"] == 30 and report["displacement_m"] > .8
              and report["changed_moving_pixels"] > 500 and report["robot"]["bend_mm"] > 5,
              "Inactive motion or stale cold process")
        if tick == 380:
            check(report["hashes"] == control["hashes"], "Validation changed a frame")
            continue
        revisions.add(report["world_hash"])
        for index, entry in enumerate(report["views"]):
            check(entry["visible_pixels"].get("7", 0) > 500 and entry["grass"]["valid"] >= 102000,
                  "Missing robot in a cold shot")
            for name in ("rgb.png", "id.u32.bin", "depth.f32.bin"):
                digest = sha(folder/f"view-{index}"/name)
                check(digest not in hashes, f"Stale {name} in cold launch")
                hashes.add(digest)
        samples.append(dict(tick=tick, wall_ms=elapsed, revision=revision(report),
                            report_sha256=sha(folder/"report.json")))
    duration = p95([s["wall_ms"] for s in samples])
    save(root/"results.json", dict(samples=samples, p95_ms=duration))
    check(len(samples) == 30 and duration < 2000, "Cold process exceeded 2 s")
    return duration


def budgets(report, validated, ao):
    verify_gameplay(report, validated, ao, grass=True, actor="robot")
    b = report["benchmark"]
    heap, bridge = b["heap"], b["bridge"]
    a, z = b["grass_first"], b["grass_last"]
    check(report["character"] == "robot" and report["robot"]["visible"]
          and report["robot"]["triangles"] == 44482 and report["robot"]["emissive_triangles"] > 0
          and report["robot"]["map_bytes"] > 0 and report["shadow_edge"] == 2048 and
          all(report[k] for k in ("refraction", "absorption", "caustics", "meniscus", "draw_bridges",
                                  "bending", "wind", "transmission", "tracks")) and
          report["grass_path"] == "indirect" and min(a["valid"], z["valid"]) >= 102000 and
          min(a["sampled"], z["sampled"]) >= 15000 and z["deflected_1cm"]*10 >= z["untouched"]*9 > 0
          and z["pressed"] > a["pressed"] and min(b["water_pixels"]) > 150000 and
          len(bridge["plank_pixels"]) == 6 and min(map(min, bridge["plank_pixels"])) > 100 and
          bridge["path_pixels"] > 4000 and bridge["fracture_ticks"] == [0]*(1 if validated else 4)
          and min(bridge["foot_impulse_ns"][-(1 if validated else 3):]) > 5000 and
          10 < max(bridge["sag_mm"]) < 65 and b["route_ticks"] == 600 and
          b["probe_ticks"] == [1, 600 if validated else 300], "Inactive workload or missing deck load")
    check(heap["frames"] == (598 if validated else 2098) and heap["setup_calls"] > 0 and
          heap["steady_calls"] == 0, "Allocation counter not running or steady allocations")
    if validated:
        return
    x, y, impulses = (np.array(b[k]).reshape(3, 600)
                      for k in ("robot_x_m", "robot_y_m", "ground_impulse_ns"))
    check(np.isfinite([x, y, impulses]).all() and (impulses >= 0).all() and
          (np.count_nonzero(impulses, axis=1) > 300).all() and np.abs(y).max() < .5 and
          (x[:, 0] < -12).all() and (x[:, -1] > 6).all() and
          all(np.array_equal(a[0], row) for a in (x, y, impulses) for row in a[1:]),
          "Missing or inconsistent repeated terrain contacts in timed frames")
    passes = b["passes_ms"]
    total = np.add(passes["grass_cull"], passes["grass_draw"])
    check(len(b["grass_instances"]) == 1800 and set(b["grass_instances"]) == {a["drawn"]} and
          min(passes["grass_cull"]) > 0 and min(passes["grass_draw"]) > 0 and
          np.array_equal(total, b["grass_ms"]) and p95(total) == b["grass_p95_ms"],
          "Inactive or miscounted indirect draw")
    costs = dict(b["passes_p95_ms"], water=b["water_p95_ms"], post=b["post_p95_ms"],
                 cull=p95(np.add(passes["cull"], passes["grass_cull"])), grass=b["grass_p95_ms"])
    for key, limit in {"cull": .6, "shadows": 1.1, "scene": 1.8, "water": 1., "post": .7,
                       "grass": 1.8}.items():
        check(costs[key] <= limit, f"{key} P95 {costs[key]} > {limit} ms")
    check(max(b["frame_ms"]) < 33.33, "Frame exceeded 33.33 ms")
    return dict(**{k: b[k] for k in ("fps", "gpu_p95_ms", "passes_p95_ms", "water_p95_ms",
                "post_p95_ms", "sim_p95_ms", "prepare_p95_ms", "frame_p99_ms", "water_pixels",
                "min_headroom_bytes", "heap", "moving_frames", "robot_pixels")},
                gtao=ao, peak_bytes=report["vram_peak_bytes"], frame_max_ms=max(b["frame_ms"]),
                grass_roots=a["valid"], grass_drawn=a["drawn"], **intervals(b))


def timings(folder, proof=None):
    if proof:
        folder.mkdir()
    data, trajectory = [], None
    for index in range(4):
        for ao in (True, False):
            validated = index == 0
            name = f"{index}-{'A' if ao else 'B'}"
            file = folder/f"{name}.json"
            if proof:
                flags = (["--validate"] if validated else []) + ([] if ao else ["--no-gtao"])
                report = proof.run("rendercheck_allocations", "capture", SCENE, *FULL, "--tick", 0,
                                   "--benchmark", *flags, timeout=100)
                save(file, report)
            else:
                report = load(file)
            row = budgets(report, validated, ao)
            if row:
                b = report["benchmark"]
                path = (b["robot_x_m"], b["robot_y_m"], b["ground_impulse_ns"])
                if trajectory is None:
                    trajectory = path
                check(path == trajectory, "A/B trajectories diverged")
                data.append(dict(name=name, **row))
                if proof:
                    print(name, round(row["fps"], 1), "FPS, GPU", round(row["gpu_p95_ms"], 3),
                          "ms, max frame", round(row["frame_max_ms"], 3), "ms", flush=True)
    return data
