#!/usr/bin/env python3
"""Compare synchronized rock shadows in display RGB and test the partition in linear HDR."""

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from verify_gpu import check, read_plane, save, sha


def read(folder, name="report.json"):
    return json.loads((folder / name).read_text())


def reference(folder, pose, elevation, river):
    run = read(folder, "run.json")
    meta = read(folder, "cycles.json")
    check(run["exit"] == 0 and meta["engine"] == "CYCLES" and meta["samples"] >= 128 and
          meta["sun_elevation_deg"] == elevation and meta["device"] == "CPU", "Wrong reference")
    for name in ("cycles.png", "cycles.json", "inputs.json", "linear.exr"):
        check(sha(folder / name) == run["outputs_sha256"][name], f"Stale {name}")
    camera = meta["camera"]
    for key in ("eye", "target"):
        check(np.allclose(np.array(pose[key+"_m"])*1000, camera[key+"_mm"], atol=.01),
              "Reference camera mismatch")
    check(camera["vertical_fov_deg"] == pose["vertical_fov_deg"], "Reference FOV mismatch")
    if river:
        inputs = read(folder, "inputs.json")
        for name in ("report.json", "terrain.f32", "shore.f32", "details.f32"):
            check([v for k, v in inputs.items() if Path(k).name == name] == [sha(river / name)],
                  f"Reference used a different river state: {name}")


def shadows(off, on, cycles, index):
    a, b = read(off), read(on)
    check(not a["gi"] and b["gi"] and a["world_hash"] == b["world_hash"] and
          a["hashes"]["binary"] == b["hashes"]["binary"] and
          a["sun_elevation_deg"] == b["sun_elevation_deg"], "Not a GI-only pair")
    av, bv = a["views"][index], b["views"][index]
    check(av["camera_pose"] == bv["camera_pose"] and av["gi_pixels"] == 0 and
          bv["gi_pixels"] > 1000, "Invalid view or inactive bounce")
    reference(cycles, bv["camera_pose"], b["sun_elevation_deg"], on if index else None)
    left, right = (p / f"view-{index}" for p in (off, on))
    for name in ("depth.f32.bin", "id.u32.bin", "shadow.png", "gtao.png", "albedo.png",
                 "normal.png", "roughness.png"):
        check(sha(left / name) == sha(right / name), f"Changed {name}")
    ids = read_plane(left, "id.u32.bin", "<u4")
    rock = ids == 6 if index else np.isin(ids, list(a["object_ids"].values()))
    # Include every fully shadowed rock, independent of the RGB difference.
    mask = rock & (np.asarray(Image.open(left / "shadow.png").convert("L")) < 15)
    check(mask.sum() > 20000, "Insufficient rock shadow")
    paths = (left / "rgb.png", right / "rgb.png", cycles / "cycles.png")
    rgb = np.stack([np.asarray(Image.open(p).convert("RGB"), dtype=float)[mask] for p in paths])
    mae = np.abs(rgb[:2] - rgb[2]).mean(axis=(1, 2))
    means = rgb.mean(axis=1)
    warmth = means[:, 0] - means[:, 2]
    check(mae[1] < .90 * mae[0], "Shadow MAE failed to improve by 10%")
    check(abs(warmth[1]-warmth[2]) < abs(warmth[0]-warmth[2]), "Color shift away from Cycles")
    return dict(pixels=int(mask.sum()), mae_off_on=mae.tolist(), rgb_off_on_cycles=means.tolist(),
                red_minus_blue=warmth.tolist(), sha256=[sha(p) for p in paths])


def underside(off, on, cycles):
    """Detect isolated GI dropouts and regular sampling patterns at the fixed arch camera."""
    def grey(path):
        return np.asarray(Image.open(path).convert("RGB"), dtype=float).mean(axis=2)

    def spikes(path):
        # One pixel of context around the 180 x 106 inspection crop.
        patch = grey(path)[207:315, 317:499]
        windows = np.lib.stride_tricks.sliding_window_view(patch, (3, 3))
        return int((patch[1:-1, 1:-1] - np.median(windows, axis=(2, 3)) > 15).sum())

    def peak(folder):
        patch = grey(folder / "view-0/lighting.png")[220:260, 320:480]
        h, w = patch.shape
        # Taper the crop to avoid measuring the discontinuity at its boundary.
        window = np.outer(np.hanning(h), np.hanning(w))
        spectrum = np.abs(np.fft.fft2(window * (patch - patch.mean())))
        frequency = np.hypot(np.fft.fftfreq(h)[:, None], np.fft.fftfreq(w)[None, :])
        return float(spectrum[(frequency > .07) & (frequency < .10)].max())

    actual, reference_count = spikes(on / "view-0/rgb.png"), spikes(cycles / "cycles.png")
    baseline, filtered = peak(off), peak(on)
    check(actual <= reference_count + 5, "Isolated bright pixels along the arch")
    check(filtered <= 1.5 * baseline, "Periodic lighting pattern under the arch")
    return dict(spikes_on_cycles=[actual, reference_count], lighting_peak_off_on=[baseline, filtered])


def partition(folder, view):
    run = read(folder)
    check(run["validation"] and not any(run[k] for k in ("sync", "errors", "warnings")), "Validation")
    result = {}
    for state in ("closed", "open"):
        paths = [folder / f"{state}-{color}" / f"view-{view}" for color in ("red", "green")]
        ids = read_plane(paths[0], "id.u32.bin", "<u4")
        check(np.array_equal(ids, read_plane(paths[1], "id.u32.bin", "<u4")), "Geometry changed")
        mask = ids == 6
        check(mask.sum() > 10000, "Missing receiver")
        if view == 1:
            check(mask.all(), "Offscreen control sees more than the receiver")
        elif state == "open":
            check((ids == read(paths[0].parent)["sender"]).any(), "Missing visible panel")
        x, y = [np.fromfile(p / "hdr.rgba16f.bin", "<f2").reshape(*ids.shape, 4)[mask, :3]
                .astype(float) for p in paths]
        delta = x - y
        changed = int((delta != 0).any(axis=1).sum())
        check(np.isfinite(delta).all(), "Invalid HDR")
        if state == "closed":
            check(changed == 0, "Light crossed the partition")
        else:
            check(changed > 1000 and delta[:, 0].mean() > 0 > delta[:, 1].mean(), "Inactive panel")
        result[state] = dict(pixels=int(mask.sum()), changed=changed, max_delta=float(abs(delta).max()))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("off", "on", "ledge-ref", "pair", "river-ref", "wall", "out"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    result = dict(ledge=shadows(args.off, args.on, args.ledge_ref, 0),
                  river=shadows(args.pair/"no-gi", args.pair/"main", args.river_ref, 1),
                  underside=underside(args.off, args.on, args.ledge_ref),
                  partition=partition(args.wall, 0), offscreen=partition(args.wall, 1))
    save(args.out, result)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
