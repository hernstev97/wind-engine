#!/usr/bin/env python3
"""Compare real captures at one fixed bridge pose and retain only compact review evidence."""
import argparse
import json
from pathlib import Path
import shutil
import tempfile

import numpy as np
from PIL import Image

from editor_window import Proof, check, safe_gpu, save, sha
from headless_window import audit_native_tests
from robot_evidence import EXAMPLE, PLAY, ROBOT, SCENE


def detail(image):
    # Same robot crop in normalized coordinates. Measure fine luminance changes
    # at a common display size after linear enlargement of the smaller inputs.
    w, h = image.size
    crop = image.crop((5*w//16, h//4, w//2, 5*h//8))
    gray = np.asarray(crop.resize((720, 810), Image.Resampling.BILINEAR).convert("L"), float)
    return float(np.mean(np.abs(np.diff(gray, n=2, axis=1))))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a fresh directory under runs/")
    audit_native_tests(args.out)
    proof = Proof(args.out, Path("build/release/bin"))
    results = {}
    try:
        for flags in [("--quality", "low"), ("--quality", "fast", "--benchmark")]:
            error = proof.run("rendercheck", *flags, expected=2, code="INVALID_INPUT")
            check(not error["device"], "Invalid quality reached Vulkan")
        for quality, size in [("fast", (1280, 720)), ("native", (1920, 1080)), ("4k", (3840, 2160))]:
            with tempfile.TemporaryDirectory(dir=args.out) as temp:
                root = args.out/Path(temp).name/"capture"
                data = proof.run("rendercheck", "capture", SCENE, *ROBOT, *PLAY, "--grass",
                                 "--views", EXAMPLE/"bridge.json", "--tick", 380, "--validate",
                                 "--verify-motion", "--quality", quality, "--out", root, timeout=90)
                safe_gpu(data)
                check(data == json.loads((root/"report.json").read_text()) and
                      data["quality"] == quality and data["changed_moving_pixels"] > 500 and
                      data["motion_tick"] == 380 and len(data["views"]) == 3, "Stale capture")
                for i, view in enumerate(data["views"]):
                    folder = root/f"view-{i}"
                    check((view["width"], view["height"]) == size and view["grass"]["sampled"] > 0
                          and view["water_pixels"] > 0, "Missing scene effect")
                    ids = np.fromfile(folder/"id.u32.bin", "<u4")
                    z = np.fromfile(folder/"depth.f32.bin", "<f4")
                    check(ids.size == size[0]*size[1] and np.isfinite(z).all() and
                          np.array_equal(ids == 0, z == 0) and
                          np.count_nonzero(ids == 7) == view["visible_pixels"]["7"] > 500,
                          "Mismatched depth, ID or robot coverage")
                    for name in ("rgb", "albedo", "normal", "roughness", "lighting", "depth", "id"):
                        with Image.open(folder/f"{name}.png") as image:
                            check(image.size == size and np.ptp(np.asarray(image)) > 20,
                                  "Wrong dimensions or blank attachment")
                target = args.out/f"{quality}.png"
                shutil.copyfile(root/"view-0/rgb.png", target)
                with Image.open(target) as image:
                    score = detail(image)
                results[quality] = dict(size=size, detail=score, sha256=sha(target),
                                        pixels=data["views"][0]["visible_pixels"]["7"],
                                        peak=data["vram_peak_bytes"], pose=data["camera_pose"],
                                        world=data["world_hash"], motion=data["changed_moving_pixels"],
                                        samples=data["samples"], sync_errors=data["sync_errors"],
                                        validation_errors=data["validation_errors"],
                                        validation_warnings=data["validation_warnings"])
        a, b, c = results.values()
        check(a["world"] == b["world"] == c["world"] and a["pose"] == b["pose"] == c["pose"]
              and a["detail"] < b["detail"] < c["detail"] and a["pixels"] < b["pixels"] < c["pixels"],
              "No increase in resolved detail at matching pose")
        save(args.out/"quality.json", results)
    finally:
        proof.finish()


if __name__ == "__main__":
    main()
