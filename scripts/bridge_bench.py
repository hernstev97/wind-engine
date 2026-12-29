"""Latency from real edits and moving native gameplay with and without GTAO."""
import json
import statistics

import numpy as np
from PIL import Image

from bench_capture import p95
from bench_editor import motion, verify_gameplay
from bridge_pixels import VIEW, geometry
from bridge_window import BRIDGE_AREA, EXAMPLE, PLAY, PLAY_BUTTON, SCENE, START, VIEWS, draft
from editor_window import (CLOCK, Editor, changed, check, decoded, ms, revision, safe_gpu,
                           save, sha)

AREA = np.s_[75:470, 250:940]


def latency(proof):
    samples = []
    for name, old, baseline, minimum in (("path", START, "before", 8000),
                                         ("bridge", proof.out/"path.scene.json", "route", 16000),
                                         ("rock", SCENE, "after", 350)):
        root = proof.out/"latency"/name
        source = draft(root, old)
        edit = EXAMPLE/f"{name}.json"
        before = decoded(proof.out/baseline/VIEW)
        base = json.loads((proof.out/baseline/"report.json").read_text())
        with Editor(proof, root, source, "--tick", "0", "--views", VIEWS) as app:
            w = app.window
            if not base["bridges"]:
                w.shortcut("b")
            w.pointer(*PLAY_BUTTON)
            old_frame = app.stable("window-before", lambda p: np.array_equal(before[AREA], p[AREA]))
            first = app.state()
            check(revision(first) == revision(base) and first["motion_tick"] == 0, "Wrong start")
            start = CLOCK()
            accepted = app.command(edit, first["revision"])
            frame = w.wait(lambda p: changed(p, old_frame, AREA) > minimum, timeout=1.5)
            presented = CLOCK()
            w.shortcut("Control_L", "s")
            saved = app.wait(lambda d: not d["dirty"] and d["revision"] > first["revision"])
            w.shortcut("p")
            paused = app.wait(lambda d: d["gpu_paused"])
            after, png = proof.capture(source, root/"after", "--views", VIEWS)
            pixels = changed(frame, old_frame, AREA)
            check(pixels == changed(before, png, AREA) and np.array_equal(frame[AREA], png[AREA]),
                  f"{name}: mismatching window / decoded PNG")
            check(revision(accepted) == revision(saved) == revision(paused) == revision(after)
                  and after["revision"] == first["revision"]+1 and after["world_hash"] != first["world_hash"]
                  and after["tick"] == after["motion_tick"] == 0, "Stale edit")
            confirmed = CLOCK()
            result = {"edit": name, "monotonic_ns": [start, presented, confirmed],
                      "e2e_change_to_window_ms": (presented-start)/1e6,
                      "e2e_change_to_png_ms": (confirmed-start)/1e6, "pixels": pixels,
                      "before": revision(base), "after": revision(after), "tick": after["tick"]}
            print(name, result, flush=True)
            samples.append(result)
            save(proof.out/"latency/results.json", samples)
            Image.fromarray(frame).save(root/"window-after.png")
            save(root/"accepted.json", accepted)
            geometry(after, root/"after")
            digest = sha(source)
            app.command(edit, first["revision"], 2, "REVISION_CONFLICT")
            check(revision(app.state()) == revision(after) and digest == sha(source), "Stale edit accepted")
            check(result["e2e_change_to_window_ms"] <= 250 and result["e2e_change_to_png_ms"] < 2000,
                  f"{name}: edit budget exceeded")
    return samples


def edit_rounds(proof):
    root = proof.out/"warm"
    source = draft(root, proof.out/"path.scene.json")
    bridge = json.loads((EXAMPLE/"bridge.json").read_text())
    samples = []
    with Editor(proof, root, source, "--views", VIEWS, "--tick", "0", validate=False) as app:
        w = app.window
        w.shortcut("b")
        w.pointer(*PLAY_BUTTON)
        reference = decoded(proof.out/"route"/VIEW)
        previous = app.stable("window-before", lambda p: np.array_equal(reference[AREA], p[AREA]))
        initial = state = app.state()
        for index in range(30):
            undo = bool(index % 2)
            command = {"schema": 1, "op": "undo"} if undo else bridge
            file = root/f"{index}.json"
            save(file, dict(command, id=f"beam-{index}"))
            start = CLOCK()
            accepted = app.command(file, state["revision"])
            image = w.wait(lambda p: changed(previous, p, BRIDGE_AREA) > 16000)
            elapsed = ms(start)
            state = app.state()
            check(revision(state) == revision(accepted) and state["revision"] == initial["revision"]+index+1
                  and state["motion_tick"] == 0 and bool(state["bridges"]) != undo
                  and (state["world_hash"] == initial["world_hash"]) == undo
                  and np.array_equal(reference[AREA], image[AREA]) == undo, "History drift")
            samples.append({"ms": elapsed, "revision": revision(state),
                            "pixels": changed(previous, image, BRIDGE_AREA), "bytes": state["vram_used_bytes"]})
            previous = image
    medians = [statistics.median(s["bytes"] for s in samples[i:i+5]) for i in range(0, 30, 5)]
    result = {"samples": samples, "p95_ms": p95([s["ms"] for s in samples]), "medians": medians,
              "drift_bytes": max(medians)-min(medians)}
    save(root/"results.json", result)
    check(result["p95_ms"] <= 250 and result["drift_bytes"] <= 64*1024**2 and min(medians) > 0 and
          not all(x < y for x, y in zip(medians, medians[1:])), "Live edit budget exceeded")
    return result["p95_ms"]


def launches(proof):
    root = proof.out/"cold"
    root.mkdir()
    flags = ["--inputs", PLAY, "--views", VIEWS, "--verify-motion"]
    baseline, _ = proof.capture(SCENE, root/"validation", *flags, tick=176)
    motion(baseline)
    geometry(baseline, root/"validation")
    samples, hashes, revisions = [], set(), set()
    for tick in range(176, 207):
        folder = root/("warmup" if tick == 176 else f"frame-{tick:03}")
        report = proof.run("rendercheck", "capture", SCENE, *flags, "--tick", tick, "--out", folder)
        wall = proof.events[-1]["ms"]
        check(report == json.loads((folder/"report.json").read_text()), "Stale diagnostic")
        safe_gpu(report, False)
        motion(report)
        views = geometry(report, folder)
        check(report["tick"] == tick and report["hashes"]["binary"] == baseline["hashes"]["binary"]
              and report["world_hash"] not in revisions and report["device"] == baseline["device"]
              and report["fractures"] == int(tick >= 195), "Stale scene or wrong build")
        revisions.add(report["world_hash"])
        for view in views:
            for name in ("rgb.png", "id.u32.bin", "depth.f32.bin"):
                digest = view["files_sha256"][name]
                check(digest not in hashes, f"Stale {name} in {folder}")
                hashes.add(digest)
        if tick == 176:
            check(report["hashes"] == baseline["hashes"], "Validation changed the image")
            continue
        samples.append({"tick": tick, "wall_ms": wall, "world_hash": report["world_hash"],
                        "report_sha256": sha(folder/"report.json"), "views": views})
    duration = p95([s["wall_ms"] for s in samples])
    save(root/"capture.json", {"samples": samples, "nearest_rank_p95_ms": duration})
    check(len(samples) == 30 and duration < 2000, "Slow rendercheck starts")
    return duration


def gameplay_result(report, name, validated, ao):
    median_ms = verify_gameplay(report, validated, ao)
    bench = report["benchmark"]
    deck = bench["bridge"]
    check(deck["path_pixels"] >= 4000 and deck["crossing_pixels"] >= 250
          and len(deck["plank_pixels"]) == 6 and min(map(min, deck["plank_pixels"])) > 400
          and deck["fracture_ticks"] == [195]*(1 if validated else 7)
          and min(deck["drop_m"]) > .9 and min(deck["sag_mm"]) > 30,
          "Inactive bridge in native gameplay")
    if validated:
        return None
    row = {key: value for key, value in bench.items()
           if key != "passes_ms" and (not isinstance(value, list) or len(value) < 10)}
    budgets = {"cull": .6, "shadows": 1.1, "scene": 1.8, "water": 1.}
    measured = dict(row["passes_p95_ms"], water=row["water_p95_ms"])
    row["post_p50_ms"] = median_ms
    row["over_pass_budget_ms"] = {k: measured[k]-v for k, v in budgets.items() if measured[k] > v}
    return dict(name=name, gtao=ao, peak_bytes=report["vram_peak_bytes"], **row)


def gameplay(proof):
    root = proof.out/"gameplay"
    root.mkdir()
    samples = []
    for index in range(4):
        for ao in (True, False):
            validated = index == 0
            flags = ["--benchmark", "--inputs", PLAY, "--views", VIEWS, "--tick", 0]
            if validated:
                flags.append("--validate")
            if not ao:
                flags.append("--no-gtao")
            report = proof.run("rendercheck", "capture", SCENE, *flags, timeout=70)
            name = f"{index}-{'A' if ao else 'B'}"
            save(root/f"{name}.json", report)
            row = gameplay_result(report, name, validated, ao)
            if row is None:
                continue
            samples.append(row)
            print(name, round(row["fps"], 1), "FPS, GPU P95", round(row["gpu_p95_ms"], 3),
                  "ms, over pass budget", row["over_pass_budget_ms"], flush=True)
    save(root/"summary.json", samples)
    return samples
