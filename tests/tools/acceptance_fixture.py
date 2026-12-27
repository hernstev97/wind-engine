"""Small synthetic capture and rebuild producers for a disposable CPU-only project."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

from PIL import Image

from setup_deps import sha256


def save(path, data):
    path.write_text(json.dumps(data))


def series(key):
    return {"samples": [{key: n, "test_exit": 0} for n in range(1, 31)], "nearest_rank_p95_ms": 29}


def capture(proof, binaries):
    proof.mkdir()
    # The three graphics-contract filenames hold inert input bytes only.
    tools = {p.name: sha256(p) for p in binaries.iterdir()}
    save(proof / "checks.json", {"binaries": tools})
    save(proof / "capture.json", {**series("wall_ms"), "binaries_sha256": tools})
    save(proof / "reloads.json", series("ms"))
    for name, code in (("SYNC_HAZARD", 3), ("VALIDATION_MISSING", 5), ("INACTIVE_MOTION", 3),
                       ("GPU_BUSY", 5), ("VRAM_CAP", 4)):
        save(proof / f"{name}.json", {"code": name, "exit_code": code})
        (proof / f"{name}.stderr.txt").write_text(name)

    color = (int(Path("color").read_text()), int(subprocess.check_output([binaries / "paint"])), 0)
    feedback = {"e2e_change_to_window_ms": 10, "e2e_change_to_png_ms": 20}
    for side in ("before", "after"):
        views = []
        for i in range(3):
            view = proof / side / f"view-{i}"
            view.mkdir(parents=True)
            image = Image.new("RGB", (4, 3))
            if side == "after":
                image.putpixel((i, 1), color)
            image.save(view / "rgb.png")
            for name in ("id.u32.bin", "depth.f32.bin"):
                (view / name).write_bytes(bytes(48))
            views.append({"files_sha256": {p.name: sha256(p) for p in view.iterdir()}})
        save(proof / side / "report.json", {"world_hash": side})
        feedback[side] = {"world_hash": side, "views": views}
    (proof / "editor/view-0").mkdir(parents=True)
    for name in ("editor/view-0/window.png", "window-after.png"):
        shutil.copyfile(proof / "after/view-0/rgb.png", proof / name)
    feedback["editor"] = {"world_hash": "after", "window_sha256": sha256(proof / "window-after.png")}
    save(proof / "feedback.json", feedback)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path)
    args = parser.parse_args()
    with Path("runs/events").open("a") as log:
        print("capture" if args.bin else "rebuild", file=log)
    if args.bin:
        capture(args.out, args.bin)
    else:
        save(args.out, series("ms"))
        if Path("runs/fail-rebuild").exists():
            sys.exit(4)
