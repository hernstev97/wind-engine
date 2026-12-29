#!/usr/bin/env python3
"""Check the moving curtain, downstream banks and immersed terrain in gallery readbacks."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


def longest(mask, drift):
    """Longest connected vertical trace, allowing the sides to curve with perspective."""
    rows = np.flatnonzero(mask.any(axis=1))
    previous = np.zeros(mask.shape[1], dtype=np.int32)
    peak, last = 0, -2
    for y in rows:
        if y != last+1:
            previous.fill(0)
        reach = previous.copy()
        for step in range(1, drift+1):
            np.maximum(reach[step:], previous[:-step], out=reach[step:])
            np.maximum(reach[:-step], previous[step:], out=reach[:-step])
        previous = (reach+1)*mask[y]
        peak = max(peak, int(previous.max()))
        last = y
    return peak


def curtain(rgb, sheet):
    # The dark sample may itself be rock, spray, or a transparent sheet
    # hiding a second strip. Only the two bright shoulders require ID 9.
    total = rgb.sum(axis=2, dtype=np.int16)
    bright = sheet & (total > 3*140) & (np.ptp(rgb, axis=2) < 26)
    left = np.cumsum(bright, axis=1, dtype=np.int32)
    inside = (left >= 5) & (left[:, -1:] - left >= 5)
    dark = inside & (total < 3*75)
    return dict(sheet_pixels=int(sheet.sum()), interior=int(inside.sum()),
                dark_pixels=int(dark.sum()), trace_rows=longest(dark, 2))


def fins(depth, water, pose):
    # Linear depth is along the camera forward axis. Recover world height
    # past the lip, excluding the one cell that straddles the drop.
    h, w = water.shape
    y, x = np.nonzero(water)
    eye = np.array(pose["eye_m"])
    f = np.array(pose["target_m"])-eye
    f /= np.linalg.norm(f)
    right = np.cross(f, [0, 0, 1])
    right /= np.linalg.norm(right)
    up = np.cross(right, f)
    scale = np.tan(np.deg2rad(pose["vertical_fov_deg"]*.5))/h
    point = eye+depth[y, x, None]*(f+scale*((2*x+1-w)[:, None]*right+(h-2*y-1)[:, None]*up))
    if not np.isfinite(point).all():
        raise ValueError("Nonfinite water depth")
    downstream = point[:, 0] > .12
    return dict(pool_pixels=int(downstream.sum()),
                above_sill=int((downstream & (point[:, 2] > -2.59)).sum()))


def submerged(rgb, ids, flags, pool):
    h, w = ids.shape
    x = np.arange(w)/w
    under = (ids == 2) & ((flags & (1 << 26)) != 0)
    transmitted = under & ((flags & (1 << 27)) != 0)
    # Reject isolated bright paths in lateral total reflection. Leave
    # openings connected to the main Snell window and ordinary waves alone.
    b = rgb[:, :, 2].astype(np.int16)
    blue = b-rgb[:, :, 1]
    bright = transmitted & ((b > 135) | ((b > 105) & (blue > 18)))
    edges = (.21, .68) if pool else (.16, .78)
    sides = []
    tir = under & ~transmitted
    for side, direction in ((x < edges[0], -1), (x > edges[1], 1)):
        half = slice(w//2, None, direction)
        separation = np.cumsum(tir[:, half], axis=1)
        isolated = (separation > w*.025) & bright[:, half] & side[half]
        sides.append(longest(isolated, 3))
    floor = (ids == 1) & (x >= .82) & (np.abs(np.arange(h)[:, None]/h-.75) <= .13)
    return dict(under=int(under.sum()), side_rows=sides, floor=int(floor.sum()),
                blue_pixels=int((floor & (blue > 6)).sum()))


def inspect(folder):
    rgb = np.asarray(Image.open(folder/"scene.png").convert("RGB"))
    h, w = rgb.shape[:2]

    def plane(name, kind="<u4"):
        return np.fromfile(folder/(name+".bin"), kind).reshape(h, w)

    ids = plane("id.u32")
    report = json.loads((folder/"report.json").read_text())
    pool = folder.name.startswith("pool")
    if pool or folder.name == "snell" or report["camera_pose"]["eye_m"][2] < -3.5:
        row = submerged(rgb, ids, plane("water-optics.u32"), pool)
        passed = (row["under"] > 10000 and max(row["side_rows"]) < h*.06 and
                  (not pool or (row["floor"] > 1000 and not row["blue_pixels"])))
    else:
        row = curtain(rgb, ids == 9)
        row.update(fins(plane("depth.f32", "<f4"), ids == 2, report["camera_pose"]))
        passed = (row["sheet_pixels"] > 1000 and row["interior"] > 1000 and
                  row["trace_rows"] < h*.035 and not row["above_sill"])
    return dict(row, tick=report["motion_tick"], passed=passed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tour", type=Path)
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--movie", type=Path)
    args = parser.parse_args()
    names = ("look", "rapids", "river-fly", "river-arch", "pool", "pool-on", "pool-off")
    folders = [args.tour/size/name for size in ("720", "1080") for name in names]
    if args.profile:
        folders.extend(args.profile/f"shot{i}" for i in (121, 132, 149, 256, 336, 452, 533, 539))
    if args.movie:
        folders.append(args.movie/"snell")
    results = {str(d): inspect(d) for d in folders}
    print(json.dumps(results, indent=2))
    if not all(row["passed"] for row in results.values()):
        raise SystemExit(3)
