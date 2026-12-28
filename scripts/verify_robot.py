#!/usr/bin/env python3
"""Verify unit-07 with the real controller, native editor and offscreen Vulkan renderer."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile
import time

from editor_window import Proof, check, save, sha
from headless_window import audit_native_tests
from robot_bench import cold, timings, warm
from robot_editor import controls, feedback, film, motion, recorded_trail, rollback
from robot_evidence import (ACTOR, ASSET, EXAMPLE, PLAY, ROBOT, SCENE, SPEC, contact, lighting, load,
                            reflection, rig)
from verify_gpu import Proof as Negatives
from verify_grass import inspect
from verify_headless import fixed, preflight


class RobotProof(Proof):
    def binaries(self):
        return {**super().binaries(), **{name: sha(self.bin/name) for name in
               ("robot_tests", "robot_import", "rendercheck_allocations")}}

    def cpu(self, name, *args, error=None):
        cmd = list(map(str, (self.bin/name, *args)))
        start = time.monotonic_ns()
        result = sp.run(cmd, capture_output=True, env=self.env, text=True, timeout=100)
        elapsed = (time.monotonic_ns()-start)/1e6
        self.events.append(dict(command=cmd, exit=result.returncode, ms=elapsed, rejection=error))
        if error:
            check(result.returncode == 2 and result.stderr.startswith(error+" ") and not result.stdout,
                  f"Invalid import accepted: {error}")
            return
        check(result.returncode == 0, f"{name}: {result.stderr[-300:]}")
        return json.loads(result.stdout)


def character(proof):
    imported = proof.cpu("robot_import", ASSET, SPEC)
    save(proof.out/"import.json", imported)
    with tempfile.TemporaryDirectory(dir=proof.out) as temp:
        # TemporaryDirectory may expand a relative parent to the full checkout path.
        folder = proof.out / Path(temp).name
        for name in ("unit-07.glb", "unit-07.manifest.json"):
            shutil.copyfile(ASSET/name, folder/name)
        modified = load(SPEC)
        modified["pivots"][12]["z_mm"] += 1
        save(folder/"rig.json", modified)
        proof.cpu("robot_import", folder, folder/"rig.json", error="ASSET_HASH")
        with (folder/"unit-07.glb").open("r+b") as stream:
            stream.seek(-1, 2)
            value = stream.read(1)[0]
            stream.seek(-1, 2)
            stream.write(bytes([value ^ 1]))
        proof.cpu("robot_import", folder, SPEC, error="ASSET_HASH")
    save(proof.out/"contacts.json", proof.cpu("robot_tests", "."))
    bad = proof.out/"bad-motion.json"
    save(bad, dict(schema=1, walk_m_s=12))
    for options in (("--character", "unknown"), (*ROBOT, "--movement-spec", bad),
                    (*ROBOT, "--robot-route", bad), ("--movement-spec", EXAMPLE/"movement-spec.json"),
                    (*ROBOT, "--benchmark"), (*ROBOT, "--ball-mass-kg", 300)):
        report = proof.run("rendercheck", "capture", SCENE, *options, expected=2, code="INVALID_INPUT")
        check(not report["device"], "Bad movement initialized Vulkan")
    return rig(Path("."), imported)


def pilot(proof):
    root = proof.out
    hero = fixed(proof, "portrait", EXAMPLE/"turnaround.json", SCENE, *ROBOT,
                 "--views", EXAMPLE/"views.json", height=1080, timeout=30)
    for name in ("front", "side", "three-quarter"):
        preflight(proof, name+"-gate", hero/name, "--require-id", ACTOR, "--min-pixels", 125000)
    preflight(proof, "portrait-layout", "--layout", hero/"layout.json")
    clip = fixed(proof, "pilot", EXAMPLE/"motion.json", SCENE, *ROBOT,
                 "--views", EXAMPLE/"chase.json", "--grass", "--fixed-camera",
                 "--video", root/"pilot/window.mp4", height=720, timeout=30)
    gate = preflight(proof, "pilot-gate", "--before", clip/"walk", "--after", clip/"step",
                     "--motion", "--require-id", ACTOR, "--min-pixels", 10000, "--min-changed", 10000)
    layout = preflight(proof, "pilot-layout", "--layout", clip/"layout.json")
    preflight(proof, "still-negative", "--before", clip/"walk", "--after", clip/"walk", "--motion",
              "--require-id", ACTOR, "--min-changed", 10000, expected=3)
    proof.capture(SCENE, root/"no-actor", *ROBOT, "--views", EXAMPLE/"views.json", "--hide-robot")
    preflight(proof, "hidden-negative", root/"no-actor", "--view", 0, "--require-id", ACTOR,
              "--min-pixels", 100, expected=3)
    return dict(motion=gate["views"], layout=layout["layout"])


def visuals(proof):
    root = proof.out
    for name, flag in (("coat", None), ("no-coat", "--no-robot-maps"), ("no-lights", "--no-robot-lights"),
                       ("no-ao", "--no-gtao"), ("no-shadow", "--no-shadows")):
        proof.capture(SCENE, root/name, *ROBOT, "--views", EXAMPLE/"views.json", *([flag] if flag else []))
    preflight(proof, "three-views", root/"coat", "--view", 0, "--view", 1, "--view", 2,
              "--require-id", ACTOR, "--min-pixels", 30000)
    shading = lighting(root)
    for key, flag in (("maps", "no-coat"), ("lights", "no-lights")):
        inspect(proof, key, root/"coat/view-0/rgb.png", root/flag/"view-0/rgb.png")
    for name, flags in (("lake", ()), ("lake-empty", ("--hide-robot",)), ("direct", ("--no-reflections",)),
                        ("direct-empty", ("--no-reflections", "--hide-robot"))):
        proof.capture(SCENE, root/name, *ROBOT, *PLAY, "--views", EXAMPLE/"bridge.json", "--grass",
                      "--water-probe", *flags, tick=392)
    mirror = reflection(root)
    inspect(proof, "reflection", root/"lake/view-1/rgb.png", root/"lake-empty/view-1/rgb.png")
    return dict(material=shading, reflection=mirror)


def verify(proof, mode):
    root = proof.out
    data = dict(schema=1, mode=mode, rig=character(proof), pilot=pilot(proof))
    save(root/"pilot.json", data)
    print("Validated GLB, pivots, motion, negative controls and layout", flush=True)
    if mode != "preflight":
        data.update(visuals(proof))
        data["controls"] = controls(proof)
        data.update(motion(proof))
        data["movie"] = film(proof)
        replay = proof.cpu("robot_tests", ".", root/"film/gaze/report.json")
        save(root/"replay.json", replay)
        data["contacts"] = contact(load(root/"contacts.json"), replay)
        data["trail"] = recorded_trail(root, replay, proof)
        print("Measured replay", data["contacts"], flush=True)
        data["reset"] = rollback(proof)
        negatives = Negatives(proof.bin, root/"negative")
        negatives.env = proof.env
        negatives.negative()
        inactive = negatives.out/"frozen-robot"
        frozen, _ = negatives.invoke("rendercheck", "capture", SCENE, *ROBOT, *PLAY, "--views",
                                     EXAMPLE/"bridge.json", "--tick", "392", "--grass", "--validate",
                                     "--no-motion", "--verify-motion", "--out", inactive, expected=3,
                                     code="INACTIVE_MOTION", label="ROBOT_STOPPED")
        check(not inactive.exists() and frozen["character"] == "robot", "Published an idle robot")
        data["feedback"] = feedback(proof, negatives)
        save(negatives.out/"commands.json", negatives.events)
        save(root/"editor-results.json", data)
        print("Matched ten restore cycles and independent CLI, editor and PNG revisions", flush=True)
    if mode == "full":
        data["warm"] = warm(proof)
        data["capture_p95_ms"] = cold(proof)
        data["gameplay"] = timings(root/"gameplay", proof)
    return dict(data, status="PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--preflight", action="store_true", help="short import, capture and layout gates")
    scope.add_argument("--visual", action="store_true", help="skip the three performance series")
    args = parser.parse_args()
    if args.out is None:
        args.out = Path("runs")/f"unit-07-{time.time_ns()}"
        sys.argv.extend(("--out", str(args.out)))
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a fresh output directory under runs/")
    args.out = Path(os.path.relpath(args.out))
    args.bin = Path(os.path.relpath(args.bin))
    audit_native_tests(args.out)
    proof = RobotProof(args.out, args.bin)
    try:
        data = verify(proof, "preflight" if args.preflight else "visual" if args.visual else "full")
    finally:
        proof.finish()
    save(args.out/"robot.json", data)
    print("PASS", args.out/"robot.json")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError, sp.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
