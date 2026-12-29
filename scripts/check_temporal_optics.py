#!/usr/bin/env python3
"""Check actual TAA decisions and isolated hot pixels on the native 60 Hz sequences."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from check_atmosphere import SIZE, read, within
from verify_gpu import check, save


def brightness(rgb):
    r, g, b = rgb[..., :3].astype(np.int16).transpose(2, 0, 1)
    return (r + 2*g + b) // 4


def spikes(previous, current, following, mask):
    """A hot pixel must exceed both adjacent frames and all eight neighbours by >8."""
    y, x = np.where(mask & (current > 180) & (current > np.maximum(previous, following)+8))
    if not len(y):
        return 0
    padded = np.pad(current, 1, constant_values=-1)
    support = np.maximum.reduce([padded[y+j, x+i] for j in range(3) for i in range(3)
                                 if (i, j) != (1, 1)])
    return int(np.count_nonzero(current[y, x] > support+8))


def history(ids, depth, code, held=None):
    now, old, accepted = code & 7, (code >> 3) & 7, (code & 64) != 0
    far = depth >= 1024
    check(np.isfinite(depth).all() and np.array_equal(far, ids == 11), "Mismatch at 1024 m")
    predicted = np.where(ids == 10, 2, np.where((ids == 2) | (ids == 9), 3, 0))
    check(np.array_equal(now, predicted), "Incorrect surface class")
    if held is not None:
        check(not ((old != 7) & (old != (held & 7))).any(), "Wrong previous TAA class")
    check(not (accepted & ((old == 2) | (now == 2))).any(), "Reused spray history")
    check(far.any() and accepted[far].mean() >= .95, "Discarded distant history")
    return int(far.sum()), int(accepted[far].sum()), int(((old == 2) & (now == 0)).sum())


def held_ridge(ids, depth, frames, codes):
    # At mountain silhouettes the subpixel jitter alternates between two
    # distant slopes. Static-camera coverage must survive the depth jump.
    far = (ids == 11).all(axis=0)
    seam = np.ptp(depth[:, far], axis=0) > 500
    check(seam.sum() >= 50, "Missing two-layer horizon")
    colors = frames[:, far, :3][:, seam].astype(np.int16)
    jump = int(abs(np.diff(colors, axis=0)).max())
    check(jump <= 8 and (codes[:, far][:, seam] & 64).all(), "Unstable distant silhouette")
    return dict(seam_pixels=int(seam.sum()), max_step=jump)


def river(folder, report, live):
    def planes(name, dtype=np.uint8, channels=()):
        return np.memmap(folder/name, dtype, "r").reshape((64, *SIZE, *channels))

    prefix = "live-" if live else ""
    ids, depth = planes(prefix+"mask.u8"), planes(prefix+"depth.f32", "<f4")
    codes = planes(prefix+"taa.u8")
    frames = planes("live.rgba" if live else "frames.rgba", channels=(4,))
    control = None if live else planes("no-bloom.rgba", channels=(4,))
    rows = report["live" if live else "trajectory"]
    result = {}
    for start, label in ((0, "still"), (32, "pan")):
        total = reused = departures = hot = impulses = reference = 0
        for i in range(start, start+32):
            row = rows[i]
            n, used, left = history(ids[i], depth[i], codes[i], codes[i-1] if 0 < i < 32 else None)
            check(n == row["far_pixels"] > 1000 and (depth[i] >= 2048).any() and
                  (ids[i] == 10).sum() == row["active_spray"] > 1000 and row["bloom_levels"] == 4,
                  "Inactive horizon, spray or bloom")
            total += n
            reused += used
            departures += left
            if control is not None:
                check(report["control"][i] == dict(row, bloom_levels=0) and row["exposure"] == 1
                      and row["exposure_samples"] == 0, "Unpaired control")
            if i in (0, 63):
                continue
            mask = (ids[i] == 2) | (ids[i] == 9) | (ids[i] == 10)
            current = brightness(frames[i])
            hot += int(np.count_nonzero(mask & (current > 180)))
            impulses += spikes(brightness(frames[i-1]), current, brightness(frames[i+1]), mask)
            if control is not None:
                reference += spikes(*(brightness(control[j]) for j in (i-1, i, i+1)), mask)
        check(departures > 1000 and hot > 1000 and impulses == 0,
              f"{label} departures={departures}, hot={hot}, fireflies={impulses}")
        result[label] = dict(distant=total, reused=reused, spray_to_solid=departures, hot=hot,
                             fireflies=impulses, control_fireflies=None if live else reference)
    result["still"].update(held_ridge(ids[:32], depth[:32], frames[:32], codes[:32]))
    return result


def visor(root, pose, binary):
    on, off = (root/f"{pose}-{mode}" for mode in ("on", "off"))
    a, b = read(on), read(off)
    for run, enabled in ((a, True), (b, False)):
        check(run["character"] == "robot" and run["hashes"]["binary"] == binary and
              run["validate_sync"] and run["sync_errors"] == run["validation_errors"] ==
              run["validation_warnings"] == 0 and run["taa"] and
              run["taa_frames"] == (31 if pose == "pan" else 0) and len(run["views"]) == 32 and
              run["bloom"] == enabled and not run["auto_exposure"], "Invalid visor sequence")
    hot = impulses = 0
    halos = []
    previous = current = mask = None
    for i, (row, ref) in enumerate(zip(a["views"], b["views"])):
        check(row["camera_pose"] == ref["camera_pose"] and row["motion_tick"] == ref["motion_tick"] == 0
              and row["bloom_levels"] == 4 and ref["bloom_levels"] == 0 and
              row["hashes"]["id.u32.bin"] == ref["hashes"]["id.u32.bin"], "Visor control drift")
        left, right = on/f"view-{i}", off/f"view-{i}"
        ids = np.fromfile(left/"id.u32.bin", "<u4").reshape(SIZE)
        following = brightness(np.asarray(Image.open(left/"rgb.png")))
        if i >= 2:
            impulses += spikes(previous, current, following, mask)
        control = np.asarray(Image.open(right/"rgb.png"), dtype=np.int16)
        r, g, b = control.transpose(2, 0, 1)
        core = (ids == 7) & (np.minimum(g, b) > np.maximum(180, r+15))
        mask = within(core, 10) & (ids == 7)
        base = brightness(control)
        halo = mask & (base < 100)
        check(core.sum() > 500 and halo.sum() > 200, "Missing emissive or bezel")
        halos.append(float(np.median((following-base)[halo])))
        hot += int(np.count_nonzero(core & (following > 180)))
        previous, current = current, following
    check(hot > 16000 and min(halos) >= 1 and impulses == 0,
          f"{pose} visor hot={hot}, halo={min(halos)}, fireflies={impulses}")
    return dict(hot=hot, min_halo=min(halos), fireflies=impulses)


def film_check(folder, binary):
    report = read(folder)
    rows = report["trajectory"]
    check(report["binary"] == binary and report["mode"] == "atmosphere" and
          report["taa_reuse"]["trajectory"] == len(rows) == 480 and
          all(row["exposure_samples"] == 4096 and row["bloom_levels"] == 4 and
              row["motion_tick"] == 151+i and row["fog_froxels"] == 160*90*48
              for i, row in enumerate(rows)), "Missing live camera trajectory")
    ev = np.log2([r["exposure"] for r in rows])
    check(report["warmup"]["trajectory"] == 240 and abs(ev[1]-ev[0]) < .003 and
          ev[100] < ev[0] - .05, "Meter not settled when leaving the arch")
    rates = np.diff(ev)*60
    check(np.ptp(ev) > .25 and rates.min() >= -1.801 and rates.max() <= 1.201,
          "Film exposure out of range")
    frames = np.memmap(folder/"frames.rgba", np.uint8, "r").reshape((480, *SIZE, 4))
    left, middle = brightness(frames[0]), brightness(frames[1])
    impulses = 0
    for frame in frames[2:]:
        right = brightness(frame)
        impulses += spikes(left, middle, right, True)
        left, middle = middle, right
    check(impulses == 0, f"Full-frame fly-through fireflies={impulses}")
    return dict(frames=len(rows), range_ev=[float(ev.min()), float(ev.max())],
                peak_ev_s=float(np.max(abs(rates))), fireflies=impulses)


def measure(test, robot, film):
    report = read(test)
    check(report["validation"] and report["errors"] == report["warnings"] == report["sync"] == 0
          and all(len(report[k]) == report["taa_reuse"][k] == 64 for k in ("trajectory", "control", "live"))
          and all(a["camera_pose"] == b["camera_pose"] for a, b in zip(report["trajectory"], report["live"])),
          "Incomplete TAA test")
    result = dict(binary=report["binary"], paired=river(test, report, False), live=river(test, report, True))
    check(sum(v["control_fireflies"] for v in result["paired"].values()) > 0, "Missing positive control")
    result["visor"] = {pose: visor(robot, pose, report["binary"]) for pose in ("still", "pan")}
    result["film"] = film_check(film, report["binary"])
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("test", "visor", "film", "out"):
        parser.add_argument("--"+key, type=Path, required=True)
    args = parser.parse_args()
    result = measure(args.test, args.visor, args.film)
    save(args.out, result)
    print(json.dumps(result, indent=2))
