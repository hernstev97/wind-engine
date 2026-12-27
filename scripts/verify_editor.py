#!/usr/bin/env python3
"""Exercise the native editor on one exclusively locked Vulkan device. Run from repository root."""
import argparse
import json
from pathlib import Path
import subprocess as sp
import sys

import numpy as np
from PIL import Image

from bench_editor import compare_native, edit_rounds, gameplay, launches, motion, visible
from check_editor_evidence import verify
from editor_clip import clips
from editor_design import design
from editor_ipc import live, rewrite, unsaved
from editor_reload import reloads
from headless_window import audit_native_tests
from editor_window import (AREA, EXAMPLE, Proof, changed, check, decoded, revision, save, sha)
from terrain_pixels import planes


def controls(proof):
    root = proof.out/"controls"
    root.mkdir()
    roll = proof.run("ball_tests", EXAMPLE)
    offset = proof.run("ball_tests", EXAMPLE, "--offset-50mm", expected=3)
    check("matching_ticks=300" in roll["stdout"] and "CONTACT_MISMATCH" in offset["stderr"],
          "Contact control missing")
    hazard = proof.run("rendercheck", "--test-sync-hazard", expected=3, code="SYNC_HAZARD")
    check(hazard["validate_sync"] and hazard["sync_errors"] == hazard["validation_errors"] == 1
          and hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE",
          "Inactive sync validation")
    cap = proof.run("rendercheck", "--validate", "--max-vram-mb", 1, expected=4, code="VRAM_CAP")
    check(cap["vram_cap_bytes"] == 1024**2 and cap["rejected_bytes"]+cap["vram_used_bytes"] >
          cap["vram_cap_bytes"] and cap["validation_errors"] == 0, "VRAM guard inactive")
    scene = EXAMPLE/"scene.json"
    args = ("--inputs", EXAMPLE/"play.json", "--verify-motion")
    inactive = proof.run("rendercheck", "capture", scene, *args, "--tick", 0, "--no-motion",
                         "--out", root/"inactive", expected=3, code="INACTIVE_MOTION")
    check(not (root/"inactive").exists(), "Published inactive motion")
    for report in (hazard, cap, inactive):
        save(root/(report["code"]+".json"), report)
    active, _ = proof.capture(scene, root/"playing", *args)
    motion(active)
    visible(root/"playing", active)
    full, original = proof.capture(scene, root/"enabled")
    visible(root/"enabled", full)
    ids, depth = planes(root/"enabled/view-0")
    result = {}
    for key, counter in (("shadows", "shadow_pixels"), ("gtao", "gtao_pixels")):
        folder = root/("no-"+key)
        report, rgb = proof.capture(scene, folder, "--no-"+key)
        other_ids, other_depth = planes(folder/"view-0")
        pixels = changed(original, rgb)
        check(report["tick"] == report["motion_tick"] == 0 and not report["playing"]
              and revision(full) == revision(report) and full["camera_pose"] == report["camera_pose"]
              and full[key] and not report[key] and np.array_equal(ids, other_ids) and
              np.array_equal(depth, other_depth) and pixels > 300 and
              full["views"][0][counter] > 300 and report["views"][0][counter] == 0,
              f"{key} control failed")
        result[key] = {"active": full["views"][0][counter], "inactive": report["views"][0][counter],
                       "changed": pixels}
    result.update(ball=roll["stdout"], rejected_offset=offset["stdout"],
                  changed_ball_pixels=active["changed_moving_pixels"])
    save(root/"controls.json", result)
    print("Fixed tick and motion controls", result, flush=True)
    return result


def compare(proof):
    out = proof.out
    root = out/"differences"
    root.mkdir()

    def run(script, *args, expected):
        command = ["python3", "-B", "scripts/"+script+".py", *map(str, args)]
        result = sp.run(command, capture_output=True, timeout=30, text=True)
        proof.events.append({"command": command, "exit": result.returncode, "expected": expected})
        check(result.returncode == expected, f"{command}: {result.stderr[:400]}")
        return result

    # A stale image with a real report must fail the same readback as the new edit.
    run("check_editor_evidence", "--pair", out/"ipc/before", out/"ipc/after", expected=0)
    stale = run("check_editor_evidence", "--pair", out/"ipc/before", out/"ipc/before", expected=3)
    check("Stale edit" in stale.stderr, "Wrong rejection")
    (root/"stale.txt").write_text(stale.stderr)
    pairs = [
        ("island", "ipc/before/view-0/rgb", "ipc/after/view-0/rgb", True),
        ("sculpt", "design/initial", "design/bank", True),
        ("lake", "design/bank", "design/basin", True),
        ("level", "design/basin", "design/level", True),
        ("undo", "design/bank", "design/undo-basin", False),
        ("shadows", "controls/enabled/view-0/rgb", "controls/no-shadows/view-0/rgb", True),
        ("gtao", "controls/enabled/view-0/rgb", "controls/no-gtao/view-0/rgb", True),
        ("shader", "reload/window-source", "reload/window-shader", True),
        ("rejected-shader", "reload/window-shader", "reload/broken-layout", False),
        ("model", "reload/window-source", "reload/window-tall", True),
        ("texture", "reload/window-tall", "reload/window-blue", True),
        ("rejected-model", "reload/window-blue", "reload/broken-gltf", False),
        ("rejected-scene", "reload/window-scene", "reload/broken-scene", False),
    ]
    for name, a, b, differs in pairs:
        where = root/name
        where.mkdir()
        for source, target in ((a, "a.png"), (b, "b.png")):
            Image.fromarray(decoded(out/(source+".png"))[AREA]).save(where/target)
        data = run("inspect_diff", where/"a.png", where/"b.png", "--montage", "--max-mae", 0,
                   "--max-peak", 0, "--max-cluster", 0, "--out", where, expected=3 if differs else 0)
        check(json.loads(data.stdout)["code"] == ("DIFFERENCE" if differs else "OK"),
              "Unexpected image difference")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new directory under runs/")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--clip", action="store_true", help="record three offscreen 720p MP4 clips")
    parser.add_argument("--bench", action="store_true", help="30 changes, 30 starts, 3 A/B laps")
    parser.add_argument("--visible", action="store_true", help="manual debugging only: show the editor on X11")
    args = parser.parse_args()
    if args.visible and args.clip:
        parser.error("Recording requires the default offscreen mode")
    root = args.out.resolve()
    if not root.is_relative_to(Path("runs").resolve()) or root.exists():
        parser.error("Choose a new directory under runs/")
    if not args.visible:
        audit_native_tests(root)
    proof = Proof(root.relative_to(Path.cwd()), args.bin, visible=args.visible)
    info = {"clips": args.clip, "benchmark": args.bench, "example_sha256":
            {f.name: sha(f) for f in EXAMPLE.iterdir() if f.is_file()}}
    try:
        info["controls"] = controls(proof)
        info["ipc"] = live(proof)
        rewrite(proof)
        unsaved(proof)
        info["design"] = design(proof)
        info["reload"] = reloads(proof)
        compare(proof)
        if args.clip:
            clips(proof)
        if args.bench:
            compare_native(proof)
            info["edit_p95_ms"] = edit_rounds(proof)
            info["rendercheck_p95_ms"] = launches(proof)
            info["gameplay"] = gameplay(proof)
    finally:
        proof.finish()
    save(proof.out/"editor.json", info)
    verify(proof.out, proof.bin)
    print("PASS", proof.out/"editor.json")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
