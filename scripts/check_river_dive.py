#!/usr/bin/env python3
"""Reconstruct the local water triangle independently from the audited 250k field."""
import json
from pathlib import Path
import sys

import numpy as np

from check_overwash import lattice
from check_rapids import field, plane, read, rgb
from setup_deps import require


def local_head(shore, eye, adaptive):
    dx, x, y = lattice(len(shore))
    i, j = np.floor((eye[:2] - x[0, 0])/dx).astype(int)
    if not (0 <= i < len(shore)-1 and 0 <= j < len(shore)-1):
        return None, False
    corners = np.s_[j:j+2, i:i+2]
    bed, depth = shore[corners][:, :, :2].reshape(4, 2).astype(float).T
    require(min(depth) > .2 and max(bed) < eye[2], "Eye over bank or inside bed")
    head = bed+depth
    flipped = bool(adaptive and head[0]+head[3] < head[1]+head[2])
    vertices = np.stack((x[corners].ravel(), y[corners].ravel(), np.ones(4)))
    faces = [[0, 1, 2], [1, 3, 2]] if flipped else [[0, 1, 3], [0, 3, 2]]
    for tri in faces:
        weights = np.linalg.solve(vertices[:, tri], [*eye[:2], 1])
        if min(weights) >= -1e-8:
            return float(weights @ head[tri]), flipped
    raise ValueError("No containing triangle")


def check(root):
    run = read(root)
    require(run["mode"] == "dive" and run["validation"] and run["samples"] == 1 and
            run["errors"] == run["warnings"] == run["sync"] == 0 and
            run["budget_checks"] >= run["frames"] and run["peak_bytes"] <= 4*2**30,
            "Invalid sync or budget evidence")
    result = {}
    shore = field(root/"dive-upper", "shore")
    for name in ("upper", "lower", "air", "dry"):
        folder = root/f"dive-{name}"
        data = read(folder)
        pose = data["views"][0]["camera_pose"]
        eye = np.array(pose["eye_m"])
        require(data["motion_tick"] == 150 and data["particles"] == 250000 and
                data["hashes"]["binary"] == run["binary"] and data["absorption"] and
                data["adaptive_diagonal"] == (name == "lower") and
                np.array_equal(shore, field(folder, "shore")), f"{name}: mismatched field")
        level, flipped = local_head(shore, eye, data["adaptive_diagonal"])
        row = result[name] = dict(eye_m=eye.tolist(), level_m=data["eye_head_m"], flipped=flipped)
        if name == "dry":
            require(level is None and data["eye_head_m"] is None, "Water outside river grid")
            continue
        row["error_mm"] = abs(level-data["eye_head_m"])*1000
        require(row["error_mm"] < .02, f"{name}: wrong local head {row}")
        ids = plane(folder)
        water = ids == 2
        blue = rgb(folder, "normal")[:, :, 2]
        if name == "air":
            require(level < eye[2] < 0 and (water & (blue > 127)).sum() > 10000,
                    "Expected air below global datum")
            continue
        require(eye[2] < level and flipped == (name == "lower"), f"{name}: missed wet topology")
        off = root/f"dive-{name}-off"
        control = read(off)
        require(not control["absorption"] and control["views"][0]["camera_pose"] == pose and
                control["hashes"]["binary"] == run["binary"] and control["motion_tick"] == 150 and
                control["eye_head_m"] == data["eye_head_m"] and np.array_equal(field(off, "shore"), shore)
                and np.array_equal(plane(off), ids) and
                np.array_equal(plane(off, "depth", "f32"), plane(folder, "depth", "f32")),
                f"{name}: unmatched absorption control")
        image = rgb(folder)
        require((image.max((1, 2)) > 12).all(), f"{name}: empty row")
        changed = abs(image.astype(np.int16)-rgb(off)).max(2) >= 3
        optics = plane(folder, "water-optics")
        below = water & (blue < 128) & (optics & (1 << 26) != 0)
        air = (optics & (1 << 27)) != 0
        tir = below & ~air & (((optics >> 8) & 255) == 255)
        # Both views are enclosed by the bed and free surface. The lower
        # camera looks into a canyon wall all the way to the Snell rim.
        sky = below & air & ((optics & (1 << 25)) == 0)
        row["uncovered"] = int((ids == 0).sum())
        row["wrong_side"] = int((water & ~below).sum())
        row["mirror_misses"] = int((below & ~air & ((optics >> 31) == 0)).sum())
        row["sky"] = int(sky.sum())
        require(row["uncovered"] == row["wrong_side"] == row["mirror_misses"] == 0 and
                np.array_equal(tir, below & ~air), f"{name}: incomplete underside {row}")
        require(row["sky"] > 0 if name == "upper" else row["sky"] == 0,
                f"{name}: unexpected sky visibility at the bank {row}")
        counts = dict(transmitted=below & air, tir=tir, absorbed_surface=below & changed,
                      absorbed_solid=np.isin(ids, [1, 6]) & changed)
        row["pixels"] = {key: int(mask.sum()) for key, mask in counts.items()}
        require(min(row["pixels"].values()) > 1000, f"{name}: missing optical paths {row}")
    require(result["upper"]["level_m"]-result["lower"]["level_m"] > 2.5, "No hydraulic step")
    return result


if __name__ == "__main__":
    print(json.dumps(check(Path(sys.argv[1])), indent=2, allow_nan=False))
