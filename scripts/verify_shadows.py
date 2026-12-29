#!/usr/bin/env python3
"""Capture WIND-28 controls under host window observation and verify the saved planes."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from check_shadows import measure
from headless_window import audit_native_tests
from verify_gpu import check, save


def collect(root):
    root.mkdir(parents=True)
    examples = Path("examples/shadows")
    binaries = Path("build/release/bin")
    env = dict(os.environ, VK_LAYER_PATH=str(Path(".cache/deps/validation/share/vulkan/explicit_layer.d").resolve()))
    events = []
    # Isolate single-pixel contacts. Bloom spreads their contribution to
    # neighbours and temporal metering would move the entire comparison.
    fixed = ("--no-bloom", "--no-auto-exposure")

    def run(*args, expected=0):
        command = list(map(str, args))
        result = subprocess.run(command, env=env, stdout=subprocess.DEVNULL, check=False)
        events.append(dict(command=command, exit=result.returncode))
        save(root/"commands.json", events)
        check(result.returncode == expected, f"Unexpected exit: {command}")

    def capture(label, scene, views, *args):
        run(binaries/"rendercheck", "capture", scene, "--views", views, "--tick", 0,
            "--validate", "--out", root/label, *fixed, *args)

    scene = root/"scene.json"
    run(binaries/"worldctl", "apply", "examples/robot/scene.json", examples/"granite.json", "--out", scene)
    hero = (scene, examples/"orbit.json", "--character", "robot", "--quality", "native", "--sun-deg", 38)
    capture("after", *hero)
    run(sys.executable, "scripts/preflight_visual.py", root/"after", "--require-id", 7, "--min-pixels", 30000)
    capture("before", *hero, "--no-csm", "--no-contact-shadows")
    capture("pcss", *hero, "--no-contact-shadows")
    capture("nogi", *hero, "--no-gi")
    feet = (examples/"feet.json", examples/"feet-views.json", "--character", "robot",
            "--quality", "native", "--sun-deg", 38)
    capture("feet", *feet)
    capture("feet-off", *feet, "--no-contact-shadows")
    for label, views, flags in (("test", "views", []), ("fixed", "views", ["--no-pcss"]),
                                ("split", "splits", [])):
        capture(label, examples/"receivers.json", examples/(views+".json"), "--sun-deg", 45, *flags)
    sweep = json.loads((examples/"splits.json").read_text())
    sweep["views"][1], sweep["views"][2] = sweep["views"][2], sweep["views"][1]
    save(root/"sweep.json", sweep)
    capture("sweep", examples/"receivers.json", root/"sweep.json", "--sun-deg", 45, "--sequence", 17)
    capture("far", examples/"receivers.json", examples/"far-sweep.json",
            "--sun-deg", 45, "--sequence", 181)
    capture("overhead", examples/"receivers.json", examples/"overhead.json",
            "--sun-deg", 45, "--sequence", 131)
    capture("distance", scene, examples/"distance.json", "--character", "robot", "--grass",
            "--sun-deg", 38, "--sequence", 121)
    for mode, name in (("gravel", "gravel"), ("gi-pair", "river-pair")):
        run(binaries/"rendercheck", "rapids", "--headless", mode, root/name, *fixed)
    capture("grass", "examples/robot/scene.json", "examples/robot/views.json", "--character", "robot", "--grass")
    held = json.loads((examples/"orbit.json").read_text())
    held["views"][1] = held["views"][0]
    save(root/"still.json", held)
    capture("still", scene, root/"still.json", "--character", "robot", "--sequence", 16)
    run(binaries/"wind_editor", scene, "--views", examples/"orbit.json", "--character", "robot",
        "--height", 1080, "--headless", "--validate", "--tick", 0,
        "--script", examples/"editor.json", "--out", root/"editor", *fixed)
    for a, b in (("before", "after"), ("pcss", "after"), ("fixed", "test")):
        run(sys.executable, "scripts/inspect_diff.py", root/a/"view-0/rgb.png", root/b/"view-0/rgb.png",
            "--montage", "--out", root/("diff-"+a), expected=3)
    save(root/"shadows.json", measure(root))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    check(not args.out.exists() and args.out.resolve().is_relative_to(Path("runs").resolve()),
          "Choose a fresh output directory under runs")
    audit_native_tests(args.out)
    collect(args.out)
