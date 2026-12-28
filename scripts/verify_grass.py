#!/usr/bin/env python3
"""Verify the live compute meadow without display access. Add --bench for Phase 0 budgets."""

import argparse
import json
from pathlib import Path
import subprocess as sp
import sys
import time

import numpy as np

from editor_window import Proof, check, decoded, safe_gpu, save, sha
from editor_shaders import ENTRIES
from grass_bench import EXAMPLE, FILM, FLAGS, PLAY, SCENE, VIEWS, cold, feedback, gameplay, warm
from grass_evidence import audit_roots, clip, cpu_replay, front, packed, read, tracks, wind_pair
from headless_window import audit_native_tests
from shader import compile_entry
from verify_headless import fixed, preflight

STILLS = {"schema": 1, "planes": True, "events": [
    {"event": "click", "widget": "Play", "expect": {"motion_tick": 0}},
    {"event": "wait", "frames": 45, "capture": "wide", "expect": {"motion_tick": 90}},
    {"event": "key", "key": "c", "capture": "close", "expect": {"motion_tick": 94}},
    {"event": "key", "key": "c", "capture": "light", "expect": {"motion_tick": 98}}]}
LANE = {"schema": 1, "planes": True, "events": [
    {"event": "key", "key": "c", "capture": "control"},
    {"event": "click", "widget": "Play", "expect": {"playing": True, "motion_tick": 0}},
    {"event": "wait", "frames": 120, "capture": "first", "expect": {"motion_tick": 240}},
    {"event": "wait", "frames": 130, "capture": "second", "expect": {"motion_tick": 500}},
    {"event": "key", "key": "space", "capture": "reset", "expect": {"motion_tick": 0}}]}
WAVE = {"schema": 1, "planes": True, "events": [
    {"event": "click", "widget": "Play", "expect": {"motion_tick": 0}},
    {"event": "wait", "frames": 32, "capture": "west"},
    {"event": "wait", "frames": 18, "capture": "middle"},
    {"event": "wait", "frames": 18, "capture": "east"}]}


class GrassProof(Proof):
    def binaries(self):
        hashes = super().binaries()
        for name in ("grass_field_tests", "rendercheck_allocations"):
            hashes[name] = sha(self.bin/name)
        return hashes


def inspect(proof, name, a, b, same=False):
    # A nonzero DIFFERENCE is required for every effect isolation. A malformed
    # input, renderer failure or a missing output is never a successful negative.
    out = proof.out/"diff"/name
    cmd = ["python3", "-B", "scripts/inspect_diff.py", str(a), str(b), "--out", str(out), "--montage", "--max-mae", "0"]
    result = sp.run(cmd, env=proof.env, text=True, capture_output=True, timeout=30)
    proof.events.append({"command": cmd, "exit": result.returncode})
    report = read(out)
    expected = 0 if same else 3
    check(report["exit_code"] == result.returncode == expected and
          report["code"] == ("OK" if same else "DIFFERENCE") and
          (report["changed_pixels"] == 0 if same else report["changed_pixels"] > 1000),
          f"{name}: unexpected difference")
    return report["changed_pixels"]


def same_scene(a, b):
    check(read(a)["camera_pose"] == read(b)["camera_pose"], "Camera moved during control")
    for file in ("scene.png", "id.u32.bin", "depth.f32.bin", "grass-id.u32.bin", "grass.std430.bin",
                 "grass-tips.f32.bin", "meadow-depth.f32.bin"):
        check(sha(a/file) == sha(b/file), f"Restore mismatch: {file} at {b}")


def effect(proof, name, on, off, filename="rgb.png"):
    for file in ("id.u32.bin", "depth.f32.bin", "grass-id.u32.bin", "grass.std430.bin"):
        check(sha(on/file) == sha(off/file), f"{name} moved geometry")
    a, b = decoded(on/filename), decoded(off/filename)
    grass = np.fromfile(on/"grass-id.u32.bin", "<u4").reshape(a.shape[:2]) != 0
    delta = (a.astype(float)-b)[grass]
    pixels = int(np.any(delta != 0, axis=1).sum())
    check(pixels > 1000, f"{name}: effect absent on grass")
    average = delta.mean(axis=0).tolist()
    if name == "transmission":
        check(average[0] > 4 and average[1] > 4 and average[1] > average[2],
              "Missing warm backlighting")
    return dict(grass_pixels=pixels, mean_rgb8_delta=average,
                pixels=inspect(proof, name, on/filename, off/filename))


def shaders(proof):
    # Validate the emitted layout and tie it to the code that actually runs.
    # Hot reload, capture and the allocation probe must use the same modules.
    folder = proof.out/"spirv"
    folder.mkdir()
    binaries = [(proof.bin/tool).read_bytes() for tool in
                ("wind_editor", "rendercheck", "rendercheck_allocations")]
    results = {}
    for entry, stage, source in ENTRIES:
        if not entry.startswith("grass"):
            continue
        path = folder/(entry+".spv")
        layout, signature = compile_entry(Path("engine/render_vk/shaders")/source, stage, entry, path,
                                          ".cache/deps/slang/bin/slangc", "spirv-val")
        code = path.read_bytes()
        check(all(code in client for client in binaries), f"Stale embedded {entry}")
        slots = {s["binding"]: s["type"]["members"][0] for s in layout["ssbos"]}
        if stage != "fragment":
            blade = slots[27]
            check(blade["array_stride"] == 64 and
                  [f["offset"] for f in blade["type"]["members"]] == [0, 12, 16, 28, 32, 40, 48, 52, 56, 60],
                  f"Incorrect std430 blade in {entry}")
        if stage == "compute":
            check(layout["entryPoints"][0]["workgroup_size"] == [256, 1, 1] and
                  slots[29]["array_stride"] == 144, f"Wrong frustum or dispatch in {entry}")
        if entry == "grassCompact":
            check([slots[i]["array_stride"] for i in (28, 30, 31, 32)] == [8, 4, 4, 16],
                  "Wrong packed index, run, indirect or tip stride")
        save(folder/(entry+".json"), layout)
        results[entry] = dict(layout_sha256=signature, spirv_sha256=sha(path))
    check(len(results) == 5, "Incomplete grass shader set")
    return results


def pilot(proof):
    def capture(name, mode):
        root = proof.out/name
        report, _ = proof.capture(SCENE, root, "--views", VIEWS, "--inputs", PLAY,
                                  mode, "--no-crossings", tick=90)
        check(report["grass_path"] == ("direct" if mode == "--direct-grass" else "indirect")
              and report["samples"] == 4 and report["shadows"] and report["gtao"] and report["agx"]
              and report["sky"] and report["water"] and report["reflections"], "Inactive lighting")
        return [audit_roots(root/f"view-{i}", entry, wind=True, direct=mode == "--direct-grass")
                for i, entry in enumerate(report["views"])]
    # Draw the CPU-filtered instances first, then compare every resolved attachment.
    direct = capture("direct", "--direct-grass")
    indirect = capture("compute", "--grass")
    check(direct == indirect and indirect[0]["valid"] >= 100000, "Insufficient or inconsistent roots")
    for i in range(3):
        a, b = (proof.out/name/f"view-{i}" for name in ("direct", "compute"))
        files = {p.name for p in a.iterdir()}
        check(files | {"grass-tips.f32.bin"} == {p.name for p in b.iterdir()} and
              all(sha(a/f) == sha(b/f) for f in files), f"Direct/indirect mismatch at view {i}")
    root = proof.out/"compute"
    preflight(proof, "vegetation", root, "--require-id", 5, "--min-pixels", 30000)
    preflight(proof, "ball", root, "--view", 0, "--require-id", read(root)["ball_id"],
              "--min-pixels", 500)
    preflight(proof, "stale", "--before", root, "--after", root, "--view", 1, "--motion",
              "--min-changed", 1000, expected=3)
    inspect(proof, "identity", proof.out/"direct/view-0/rgb.png", root/"view-0/rgb.png", True)
    return indirect


def edits(proof):
    events = json.loads((EXAMPLE/"edits.json").read_text())
    folder = fixed(proof, "edits", EXAMPLE/"edits.json", SCENE, *FLAGS, timeout=60)
    gate = preflight(proof, "edit-layout", "--layout", folder/"layout.json")
    events["planes"] = False
    rgb = fixed(proof, "rgb", events, SCENE, *FLAGS, timeout=60)
    check(sha(rgb/"layout.json") == sha(folder/"layout.json"), "Readback changed layout")
    matching = []
    for event in events["events"]:
        if name := event.get("capture"):
            check(not (rgb/name/"id.u32.bin").exists() and (folder/name/"id.u32.bin").is_file() and
                  sha(rgb/name/"rgb.png") == sha(folder/name/"rgb.png"), f"Readback changed {name}")
            matching.append(name)
    draft = folder/"draft"
    same_scene(draft, folder/"rejected")
    same_scene(draft, folder/"on")
    same_scene(folder/"pathRedo", folder/"stopped")
    active = audit_roots(folder/"playing", read(folder/"playing"), wind=True)
    check(active["pressed"] > 0 and
          np.array_equal(packed(folder/"playing")[0], packed(folder/"pathRedo")[0]),
          "Play failed to preserve the painted distribution or record pressure")
    before = read(draft)
    ids, roots = packed(draft)
    check(not (folder/"off/grass.std430.bin").exists() and
          5 not in np.fromfile(folder/"off/id.u32.bin", "<u4"), "Grass toggle inactive")
    disabled = inspect(proof, "grass", folder/"on/scene.png", folder/"off/scene.png")
    check(sha(draft/"depth.f32.bin") == sha(folder/"brush/depth.f32.bin"), "Brush changed depth")
    shown = decoded(folder/"brush/scene.png")
    diff = np.any(shown != decoded(draft/"scene.png"), axis=2)
    mask = np.fromfile(draft/"grass-id.u32.bin", "<u4").reshape(diff.shape) != 0
    check(diff.sum() > 1000 and diff[mask].sum() > 100, "Missing brush ring on grass")
    result = dict(layout=gate["layout"], matching_rgb=matching, grass_pixels=disabled, playing=active,
                  brush_pixels=int(diff.sum()), brush_on_grass=int(diff[mask].sum()))
    for name, undo, redo in (("raised", "undo", "redo"), ("water", "lakeUndo", "lakeRedo"),
                             ("road", "pathUndo", "pathRedo")):
        after = read(folder/name)
        actual = audit_roots(folder/name, after, wind=False)
        same_scene(draft, folder/undo)
        same_scene(folder/name, folder/redo)
        a, b = read(folder/undo), read(folder/redo)
        check(before["world_hash"] == a["world_hash"] != b["world_hash"] == after["world_hash"]
              and after["revision"]+1 == a["revision"] == b["revision"]-1 and
              actual["valid"] != len(ids), f"Stale {name} edit")
        new_ids, new = packed(folder/name)
        if name == "road":
            command = json.loads(read(folder/"path")["command"])
            start, end = np.array(command["points_mm"])/1000
            axis = end-start
            delta = new[:, :2]-start
            t = np.clip((delta @ axis)/(axis @ axis), 0, 1)
            check(np.linalg.norm(delta-t[:, None]*axis, axis=1).min() > command["width_mm"]/2000,
                  "Edited path contains grass")
        elif name == "water":
            command = json.loads(read(folder/"pond")["command"])
            within = np.linalg.norm(new[:, :2]-np.array(command["center_mm"])/1000, axis=1)
            check(np.all((within > command["radius_mm"]/1000) |
                         (new[:, 2] > command["water_level_mm"]/1000+.05)), "Submerged root")
        else:
            _, i, j = np.intersect1d(ids, new_ids, return_indices=True)
            check((new[j, 2]-roots[i, 2] > .1).sum() > 100, "Stale surface anchors")
        result[name] = dict(revisions=[after["revision"], a["revision"], b["revision"]],
                            valid=actual["valid"], pixels=inspect(proof, name, draft/"scene.png",
                                                                 folder/name/"scene.png"))
    return result


def boundary(proof):
    views = json.loads(VIEWS.read_text())
    views["views"][1] = dict(eye_mm=[0, 0, 50000], target_mm=[0, 1000, 80000], vertical_fov_deg=50)
    # All four terrain corners are inside both the planes and the 100 m
    # range. Exercise a full primary list immediately after an empty one.
    views["views"][2] = dict(eye_mm=[0, -38000, 55000], target_mm=[0, 0, 0], vertical_fov_deg=68)
    save(proof.out/"boundary-views.json", views)
    script = {"schema": 1, "planes": True, "events": [
        {"event": "capture", "capture": "original"},
        {"event": "key", "key": "c", "capture": "empty"},
        {"event": "key", "key": "c", "capture": "far"},
        {"event": "key", "key": "c", "capture": "again"}]}
    root = fixed(proof, "boundary", script, SCENE, "--views", proof.out/"boundary-views.json",
                 "--grass", "--no-crossings", height=1080, timeout=60)
    empty = audit_roots(root/"empty", read(root/"empty"), minimum=0, wind=False)
    distant = audit_roots(root/"far", read(root/"far"), wind=False)
    check(empty["drawn"] == empty["sampled"] == empty["detail"] == distant["detail"] == 0
          and distant["drawn"] == distant["valid"] >= 100000, "Stale indirect arguments after camera change")
    same_scene(root/"original", root/"again")
    return dict(empty=empty, far=distant)


def record(proof):
    def editor(name, script, camera, *extra):
        return fixed(proof, name, script, SCENE, "--views", camera, "--grass", "--no-crossings",
                     *extra, height=1080, timeout=120)
    hud = editor("hud", {"schema": 1, "planes": True, "events": [
        {"event": "move", "x": 1280, "y": 876, "capture": "brush"},
        {"event": "click", "widget": "Licht", "capture": "panel"}]}, FILM)
    layout = preflight(proof, "hud-layout", "--layout", hud/"layout.json")
    stills = editor("wind", STILLS, VIEWS)
    calm = editor("calm", STILLS, VIEWS, "--no-wind")
    dark = editor("opaque", STILLS, VIEWS, "--no-transmission")
    wave = editor("wave", WAVE, FILM)
    preflight(proof, "wind-motion", "--before", calm/"close", "--after", stills/"close",
              "--motion", "--min-changed", 10000)
    result = {"hud": layout["layout"], "close": wind_pair(stills/"close", calm/"close"),
              "front": front([wave/name for name in ("west", "middle", "east")]),
              "wind_pixels": inspect(proof, "wind", calm/"close/scene.png", stills/"close/scene.png"),
              "light": effect(proof, "transmission", stills/"light", dark/"light", "scene.png")}
    for name in ("shadows", "gtao"):
        proof.capture(SCENE, proof.out/name, *FLAGS, "--inputs", PLAY, "--no-"+name, tick=90)
        result[name] = effect(proof, name, proof.out/"compute/view-1", proof.out/name/"view-1")
    tracks_on = editor("tracks", LANE, FILM, "--no-wind")
    clean = editor("unmarked", LANE, FILM, "--no-wind", "--no-tracks")
    same_scene(tracks_on/"control", tracks_on/"reset")
    result["tracks"] = tracks(tracks_on, clean)
    for name in ("first", "second"):
        result[name+"_pixels"] = inspect(proof, name, clean/name/"scene.png", tracks_on/name/"scene.png")
    result["deeper_pixels"] = inspect(proof, "deeper", tracks_on/"first/scene.png",
                                     tracks_on/"second/scene.png")
    preflight(proof, "deeper-motion", "--before", tracks_on/"first", "--after", tracks_on/"second",
              "--motion", "--min-changed", 10000)
    film = editor("film", EXAMPLE/"events.json", FILM, "--video", proof.out/"film/window.mp4")
    result["layout"] = preflight(proof, "film-layout", "--layout", film/"layout.json")["layout"]
    result["video"] = clip(film, result["layout"]["frames"], proof.events)
    binary = proof.bin/"grass_field_tests"
    cmd = [str(binary), str(SCENE), "evidence", str(film)]
    run = sp.run(cmd, env=proof.env, text=True, capture_output=True, timeout=90)
    proof.events.append(dict(command=cmd, exit=run.returncode))
    check(run.returncode == 0, "Editor uploads differ from CPU replay or terrain")
    (proof.out/"playback.log").write_text(run.stdout)
    result["cpu_replay"] = cpu_replay(film, result["tracks"], run.stdout)
    same_scene(film/"opening", film/"reset")
    for step in ("outward", "return", "first", "second", "turn"):
        audit_roots(film/step, read(film/step), wind=True)
    for step in ("first", "second"):
        check(sha(film/step/"meadow-depth.f32.bin") == sha(tracks_on/step/"meadow-depth.f32.bin"),
              "Wind changed the Jolt pressure field")
    static = editor("near-calm", dict(STILLS, events=STILLS["events"][:2]), FILM, "--no-wind")
    result["near"] = wind_pair(film/"near", static/"wide")
    check(result["near"]["sampled"] >= 25000, "Fewer than 25k post-depth roots")
    check(min(result["near"]["maximum_drop_mm"], result["close"]["maximum_drop_mm"]) > 50,
          "The gust moved the tips without lowering the canopy")
    return result


def allocations(proof):
    path = proof.bin/"rendercheck_allocations"
    report = proof.run(path.name, "capture", SCENE, "--benchmark", "--inputs", PLAY, "--views",
                       FILM, "--tick", 0, "--grass", "--validate", timeout=70)
    save(proof.out/"allocations.json", report)
    safe_gpu(report)
    heap = report["benchmark"]["heap"]
    check(heap["frames"] == 598 and heap["setup_calls"] > 0 and not heap["steady_calls"] and
          report["benchmark"]["grass_last"]["pressed"] >= 100, "Inactive or allocating grass frames")
    return dict(heap, binary_sha256=sha(path))


def disabled(proof):
    # Correctly drawn static grass cannot establish wind or load activity.
    invalid = proof.run("rendercheck", "capture", SCENE, "--grass", "--direct-grass",
                        expected=2, code="INVALID_INPUT")
    check(not invalid["device"], "Ambiguous draw path reached device initialization")
    result = {}
    for switch in ("--no-wind", "--no-tracks"):
        report = proof.run("rendercheck", "capture", SCENE, "--benchmark", "--inputs", PLAY, "--views",
                           FILM, "--tick", 0, "--grass", "--validate", switch, timeout=70,
                           expected=3, code="INACTIVE_MOTION")
        save(proof.out/(switch[2:]+".json"), report)
        safe_gpu(report)
        counts = result[switch] = report["grass"]
        check(counts["sampled"] >= 25000 and (counts["pressed"] == 0) == (switch == "--no-tracks")
              and (counts["deflected_1cm"] == 0) == (switch == "--no-wind"), "Wrong disabled control")
    return result


def verify(proof, preflight_only, bench):
    result = {"schema": 1, "shaders": shaders(proof), "direct_and_indirect": pilot(proof), "edits": edits(proof),
              "boundary": boundary(proof)}
    save(proof.out/"pilot.json", result)
    print("Preflight passed", result["direct_and_indirect"][0], flush=True)
    if not preflight_only:
        result.update(feedback=feedback(proof), allocations=allocations(proof), disabled=disabled(proof))
        result.update(record(proof))
        print("Visible near roots", result["near"], flush=True)
        save(proof.out/"visual.json", result)
    if bench:
        result.update(warm=warm(proof), cold_p95_ms=cold(proof), gameplay=gameplay(proof))
    return dict(result, status="PASS", preflight_only=preflight_only, benchmark=bench)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, help="new directory under runs/")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--preflight", action="store_true", help="check the pilot before larger runs")
    mode.add_argument("--bench", action="store_true", help="also measure 30 edits, 30 starts and 3 A/B pairs")
    args = parser.parse_args()
    if args.out is None:
        args.out = Path("runs")/f"grass-{time.time_ns()}"
        sys.argv.extend(("--out", str(args.out)))
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a new directory under runs/")
    audit_native_tests(args.out)
    proof = GrassProof(args.out, args.bin)
    try:
        result = verify(proof, args.preflight, args.bench)
    finally:
        proof.finish()
    save(proof.out/"grass.json", result)
    print("PASS", proof.out/"grass.json", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError, sp.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
