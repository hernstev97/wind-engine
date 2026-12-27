#!/usr/bin/env python3
"""Exercise real SDL/Vulkan presentation and software resize inside headless gamescope."""

import argparse
import json
import os
from pathlib import Path
import shutil
import sys

import numpy as np

from editor_window import EXAMPLE, Editor, Proof, check, decoded, exact, safe_gpu, save
from headless_window import Desktop, isolate_window_tests, require_nested


def resize(client, height):
    client.width, client.height = height * 16 // 9, height
    client.window.configure(width=client.width, height=height)
    client.display.sync()
    client.wait(lambda pixels: np.ptp(pixels) > 160)


def smoke(proof):
    require_nested(proof.env)
    scene = proof.out/"scene.json"
    shutil.copyfile(EXAMPLE/"scene.json", scene)
    # Positive control for the same observer on the private X server. The
    # outer observer must independently see zero new windows on the host.
    nested = Desktop()
    with Editor(proof, proof.out, scene, "--tick", "0") as app:
        client = app.window
        check(nested.sample() == {("X11", client.window.id)}, "Private SDL window was not observed")
        client.pointer(112, 33)
        before = app.stable("swapchain")
        active = app.state()
        check(active["render_target"] == "swapchain" and not active["gpu_paused"], "Expected SDL swapchain")
        proof.run("rendercheck", "capture", scene, "--out", proof.out/"refused",
                  timeout=2, expected=5, code="GPU_BUSY")
        client.click(854, 37)
        paused = app.wait(lambda d: d["gpu_paused"])
        frozen = app.stable("software")
        check(exact(frozen, before) and not np.array_equal(frozen[:70], before[:70]),
              "Expected the same scene under a redrawn software toolbar")
        resize(client, 720)
        large = app.stable("software-resized")
        check(large.shape == (720, 1280, 3) and np.ptp(large[570:, 960:]) > 50,
              "Missing software pixels after expansion")
        report, reference = proof.capture(scene, proof.out/"while-paused")
        check(exact(reference, frozen) and app.state()["presented_frames"] == paused["presented_frames"],
              "The paused editor changed the scene or submitted a GPU frame")
        client.shortcut("p")
        app.wait(lambda d: not d["gpu_paused"] and d["gpu_resumes"] == 1)
        resumed = app.stable("resumed-resized")
        check(resumed.shape == large.shape and not np.array_equal(resumed[:70], large[:70]),
              "Resume did not update the large swapchain")
        # Pausing from a resized swapchain must still use the native scene as the frozen frame.
        client.shortcut("p")
        app.wait(lambda d: d["gpu_paused"] and d["gpu_pauses"] == 2)
        again = app.stable("software-again")
        check(np.array_equal(again[110:600, 310:1200], large[110:600, 310:1200]),
              "Pause after resize changed the frozen scene")
        client.shortcut("p")
        app.wait(lambda d: not d["gpu_paused"] and d["gpu_resumes"] == 2)
        resize(client, 540)
        client.pointer(112, 33)
        final = app.stable("restored")
        check(exact(before, final) and app.state()["presented_frames"] > paused["presented_frames"],
              "Failed to restore native presentation")
    observer = nested.finish()
    check(observer["before"] == observer["after"] == 0 and observer["new_wind_windows"] == 1,
          "Private window observer did not see the complete mapping lifecycle")
    save(proof.out/"private-display.json", observer)
    editor = json.loads((proof.out/"editor.json").read_text())
    check(editor["device"] == report["device"] and editor["gpu_resumes"] == editor["gpu_pauses"] == 2,
          "Device or pause accounting changed")
    # Repeat the same inputs without a surface and compare every pixel,
    # including the German toolbar, revision badge and paused software overlay.
    script, direct = proof.out/"parity.json", proof.out/"offscreen"
    save(script, {"schema": 1, "events": [
        {"event": "move", "x": 112, "y": 33, "capture": "active"},
        {"event": "click", "x": 854, "y": 37, "capture": "paused"},
        {"event": "key", "key": "p"},
        {"event": "move", "x": 112, "y": 33, "capture": "restored"}]})
    native = proof.run("wind_editor", scene, "--headless", "--watch", "--tick", "0", "--validate",
                       "--ipc", proof.out/"direct.sock", "--script", script, "--out", direct)
    safe_gpu(native)
    parity = {name: int(np.count_nonzero(np.any(image != decoded(direct/name/"rgb.png"), axis=2)))
              for name, image in (("active", before), ("paused", frozen), ("restored", final))}
    check(native["render_target"] == "offscreen" and native["device"] == editor["device"] and
          not any(parity.values()), f"Offscreen/swapchain pixel differences: {parity}")
    save(proof.out/"smoke.json", {"status": "PASS", "window_system": "SDL3/X11",
                                  "device": editor["device"], "heights": [540, 720, 540],
                                  "different_pixels": parity,
                                  "gpu_pauses": 2, "gpu_resumes": 2, "rendercheck": [5, 0],
                                  "validation_errors": editor["validation_errors"],
                                  "sync_errors": editor["sync_errors"]})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    args = parser.parse_args()
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a new directory under runs/")
    isolate_window_tests(args.out)
    require_nested(os.environ)
    proof = Proof(args.out, args.bin, swapchain=True)
    try:
        smoke(proof)
    finally:
        proof.finish()
    print("PASS", args.out/"smoke.json")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
