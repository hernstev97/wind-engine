#!/usr/bin/env python3
"""Measure WIND-29 on frozen Rapids controls and a live offscreen sequence."""

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from verify_gpu import check, save, sha


SIZE = (1080, 1920)
SCENE = ("revision", "world_hash", "river_rocks", "sun_elevation_deg", "gi",
         "contact_shadows", "horizon")


def read(folder):
    return json.loads((folder / "report.json").read_text())


def luma(rgb):
    return rgb @ np.array([.2126, .7152, .0722], dtype=np.float32)


def rgb(folder):
    with Image.open(folder / "rgb.png") as im:
        check(im.mode == "RGB" and im.size == SIZE[::-1], "Invalid display plane")
        return np.asarray(im, dtype=np.float32)


def hdr(folder):
    data = np.fromfile(folder / "hdr.rgba16f.bin", "<f2").reshape(*SIZE, 4)
    check(np.isfinite(data).all(), "Nonfinite HDR")
    return data[:, :, :3].astype(np.float32)


def gradient(y, mask):
    # Restrict both ends of each edge to the same depth band and material.
    dx = abs(np.diff(y, axis=1))[mask[:, 1:] & mask[:, :-1]]
    dy = abs(np.diff(y, axis=0))[mask[1:] & mask[:-1]]
    check(dx.size + dy.size > 0, "Missing edges")
    return float((dx.sum(dtype=float) + dy.sum(dtype=float)) / (dx.size + dy.size))


def layers(ids, depth, clear, mist, before, after):
    check(np.isfinite(depth).all() and (depth >= 0).all() and
          np.array_equal(depth == 0, ids == 0) and np.array_equal(depth >= 1024, ids == 11),
          "Horizon depth and ID disagree")
    bands = [(ids == 6) & (depth < 5), (ids == 11) & (depth < 2048), depth >= 2048]
    rows = []
    inputs = [(luma(clear), luma(mist)), (luma(before), luma(after))]
    for mask in bands:
        check(mask.sum() >= 1000, "Missing depth band")
        ratios, shifts = [], []
        for (off, on), (src, dst) in zip(inputs, ((clear, mist), (before, after))):
            base = gradient(off, mask)
            check(base > 0, "Flat control")
            ratios.append(gradient(on, mask) / base)
            diff = dst[mask] - src[mask]
            shifts.append(float((diff[:, 2] - diff[:, 0]).mean()))
        rows.append(dict(pixels=int(mask.sum()), depth_m=[float(depth[mask].min()), float(depth[mask].max())],
                         contrast_hdr=ratios[0], contrast_display=ratios[1],
                         blue_minus_red_hdr=shifts[0], blue_minus_red_display=shifts[1]))
    rock, ridge, far = rows
    check(.95 <= rock["contrast_hdr"] <= 1.05 and .9 <= rock["contrast_display"] <= 1.05
          and abs(rock["blue_minus_red_hdr"]) < .01, "Lost near rock contrast")
    check(.03 < ridge["blue_minus_red_hdr"] < far["blue_minus_red_hdr"] - .01 and
          5 < ridge["blue_minus_red_display"] < far["blue_minus_red_display"] and
          0 < far["contrast_hdr"] < ridge["contrast_hdr"] < .9, "Missing blue depth layering")
    return dict(near=rock, ridge=ridge, far=far)


def spray(ids, difference, display):
    mask = ids == 10
    check(np.all(difference >= 0), "Spray darkening")
    lit = luma(difference)[mask]
    check((lit > .01).sum() > 1000 and (luma(display)[mask] > 1).sum() > 1000,
          "Insufficient spray scattering")
    # Mist is composited after GI. Even a small linear response on the
    # receiver indicates a leak. The display is allowed to spread bloom.
    outside = difference[~mask]
    check(not outside.any(), "Spray light leaked outside the visible layer")
    return dict(pixels=int(mask.sum()), lit=int((lit > .01).sum()), mean_gain=float(lit.mean()),
                outside_pixels=int(outside.any(axis=1).sum()))


def against_sky(ids, z, opaque, empty, gain):
    mask = ids == 10
    sky = (opaque == 0) & empty
    front = sky & mask
    rock = (opaque > 0) & mask
    check(np.isfinite(z).all() and np.array_equal(z == 0, ids == 0) and
          (front.sum() > 10000 and (sky & ~mask).sum() > 10000 and rock.sum() > 10000) and
          (z[mask] > 0).all() and (z[mask] < 4).all() and (z[rock] <= opaque[rock]).all(),
          "Missing separated spray depth")
    check((gain[front] > .01).sum() > 1000 and not gain[~mask].any(), "Invalid spray over sky")
    return dict(sky_pixels=int(front.sum()), solid_pixels=int(rock.sum()),
                lit=int((gain[front] > .01).sum()), range_m=[float(z[front].min()), float(z[front].max())])


def spray_edge(mask, display):
    # Compare only the outer pixel of each actual, depth-tested silhouette.
    # Hard opacity cutoffs leave a contour even if no light leaks outside it.
    edge = mask & within(~mask, 1)
    check(edge.sum() > 1000, "Insufficient spray boundary")
    peak = float(np.percentile(abs(display[edge]), 99))
    check(peak < 2, "Backlit spray contour")
    return dict(pixels=int(edge.sum()), p99=peak)


def receiver(root, capture, ids, depth):
    # Hold the SPH surface, droplets, GI and lighting fixed. Hide only the
    # transparent layer and check the receiver behind it pixel for pixel.
    on, off = root/"beneath", root/"receiver"
    original, control = read(on), read(off)
    reference, row = original["views"][0], control["views"][0]
    check(original["spray_layer"] and not control["spray_layer"] and
          all(control[key] == capture[key] for key in SCENE) and
          control["hashes"]["binary"] == capture["binary"] and control["motion_tick"] == 150 and
          control["fog"] and control["spray_light"] and row["exposure"] == 1 and
          row["camera_pose"] == reference["camera_pose"] and
          row["gi_pixels"] == reference["gi_pixels"] and (row["gi_pixels"] > 0) == capture["gi"],
          "Mismatched receiver control")
    a, b = on/"view-0", off/"view-0"
    for plane in ("contact.png", "lighting.png", "gtao.png", "shadow.png", "normal.png",
                  "albedo.png", "opaque-depth.f32.bin", "wetness.png", "triplanar_rock.png"):
        check(sha(a/plane) == sha(b/plane), f"Spray changed underlying {plane}")
    underlying = np.fromfile(b/"id.u32.bin", "<u4").reshape(SIZE)
    z = np.fromfile(b/"depth.f32.bin", "<f4").reshape(SIZE)
    mist = ids == 10
    check(not (underlying == 10).any() and np.array_equal(underlying[~mist], ids[~mist]) and
          np.array_equal(z[~mist], depth[~mist]) and np.all((z == 0) | (depth <= z)) and
          np.array_equal(hdr(a)[~mist], hdr(b)[~mist]), "Spray and receiver coverage disagree")
    with Image.open(b/"contact.png") as im:
        contacts = np.asarray(im)[:, :, 0] < 255
    covered = int((mist & (underlying == 6) & contacts).sum())
    thin = reference["thin_spray_contacts"]
    check(covered > 1000 and 0 < thin <= int((mist & contacts).sum()) and
          row["thin_spray_contacts"] == 0, "Missing contact shadows under thin spray")
    masks = {}
    for name in ("wetness", "triplanar_rock"):
        with Image.open(a/(name+".png")) as im:
            masks[name] = int(np.count_nonzero(np.asarray(im)[:, :, 0][mist]))
        check(masks[name] > 1000, f"Missing {name} under spray")
    return dict(covered_contacts=covered, thin_contacts=thin, gi_pixels=row["gi_pixels"], **masks)


def beneath(root, capture):
    on, off = root/"beneath", root/"beneath-control"
    for folder in (on, off):
        report = read(folder)
        row = report["views"][0]
        check(all(report[key] == capture[key] for key in SCENE) and
              report["hashes"]["binary"] == capture["binary"] and report["motion_tick"] == 150 and
              report["fog"] and report["spray_layer"] and report["spray_light"] == (folder == on) and
              row["exposure"] == 1 and
              row["camera_pose"] == read(on)["views"][0]["camera_pose"], "Invalid upward view")
    a, b = on/"view-0", off/"view-0"
    for plane in ("id.u32.bin", "depth.f32.bin", "opaque-depth.f32.bin", "normal.png"):
        check(sha(a/plane) == sha(b/plane), "Unmatched spray silhouette")
    ids = np.fromfile(a/"id.u32.bin", "<u4").reshape(SIZE)
    z = np.fromfile(a/"depth.f32.bin", "<f4").reshape(SIZE)
    opaque = np.fromfile(a/"opaque-depth.f32.bin", "<f4").reshape(SIZE)
    # A resolved water sheet can occlude the opaque sky. Exclude it using
    # the receiver normal, which remains cleared only on uncovered sky.
    with Image.open(a/"normal.png") as im:
        empty = ~np.asarray(im).any(axis=2)
    delta = hdr(a)-hdr(b)
    display = rgb(a)-rgb(b)
    spray(ids, delta, display)
    return dict(**against_sky(ids, z, opaque, empty, luma(delta)),
                edge=spray_edge(ids == 10, luma(display)), receiver=receiver(root, capture, ids, z))


def clouds(ids, depth, dimming):
    ridge = dimming[ids == 11]
    close = dimming[(ids == 6) & (depth < 4)]
    check(ridge.size and close.size and np.mean(ridge) > .001 and
          np.percentile(ridge, 90) - np.percentile(ridge, 10) > .001 and
          abs(close).mean() < .001 and not dimming[ids == 0].any(), "Lost cloud modulation")
    return dict(horizon_mean=float(ridge.mean()), horizon_p10_p90=np.percentile(ridge, [10, 90]).tolist(),
                near_mae=float(abs(close).mean()))


def within(mask, radius):
    n = 2*radius + 1
    area = np.pad(mask, ((radius+1, radius), (radius+1, radius)))
    area = area.cumsum(0, dtype=np.int32).cumsum(1, dtype=np.int32)
    return area[n:, n:] + area[:-n, :-n] - area[n:, :-n] - area[:-n, n:] > 0


def spread(ids, source, delta):
    # Select highlights from pre-display HDR, independently of any bloom
    # response. Require brighter dark neighbours and falloff farther away.
    result = {}
    for key, material in (("water", 2), ("rock", 6)):
        core = (ids == material) & (source > 1)
        halo = within(core, 8) & (source < .18)
        ring = within(core, 32) & ~within(core, 16) & (source < .18)
        check(core.sum() >= 50 and min(halo.sum(), ring.sum()) >= 100, f"Insufficient {key} glints")
        center, near, far = (float(np.median(delta[m])) for m in (core, halo, ring))
        check(center < 0 and near >= 1 and near > far, f"No spatial bloom around {key} highlights")
        result[key] = dict(highlights=int(core.sum()), halo=int(halo.sum()),
                           median_core=center, median_halo=near, median_ring=far)
    return result


def near_materials(root, binary):
    controls = ("off", "on", "no-clouds")
    baseline = read(root/"off")
    for mode in controls:
        report = read(root/mode)
        check(report["hashes"]["binary"] == binary and report["validate_sync"] and
              report["sync_errors"] == report["validation_errors"] == report["validation_warnings"] == 0
              and report["motion_tick"] == 0 and report["character"] == "robot" and
              report["world_hash"] == baseline["world_hash"] and not report["auto_exposure"] and
              report["bloom"] == report["fog"] == (mode != "off") and report["clouds"] == (mode == "on")
              and len(report["views"]) == 3, "Invalid near control")
        for i, row in enumerate(report["views"]):
            check(row["exposure"] == 1 and row["camera_pose"] == baseline["views"][i]["camera_pose"],
                  "Near camera or exposure changed")
            for plane in ("id.u32.bin", "depth.f32.bin", "grass-id.u32.bin"):
                check(sha(root/mode/f"view-{i}"/plane) == sha(root/"off"/f"view-{i}"/plane),
                      "Near geometry changed")
    result = []
    for i in range(3):
        off, on, clear = (root/name/f"view-{i}" for name in controls)
        ids = np.fromfile(on/"id.u32.bin", "<u4").reshape(SIZE)
        depth = np.fromfile(on/"depth.f32.bin", "<f4").reshape(SIZE)
        src, dst, unshadowed = (luma(hdr(p)) for p in (off, on, clear))
        before, after = luma(rgb(off)), luma(rgb(on))
        row = {}
        for material, code in (("unit-07", 7), ("grass", 5), ("terrain", 1)):
            mask = (ids == code) & (depth > 0) & (depth < 5)
            check(mask.sum() > 1000 and unshadowed[mask].mean() > 0, f"Missing near {material}")
            cloud = float(dst[mask].mean(dtype=float) / unshadowed[mask].mean(dtype=float))
            linear = gradient(dst, mask) / gradient(src, mask)
            displayed = gradient(after, mask) / gradient(before, mask)
            check(abs(cloud-1) < .01 and .95 <= linear <= 1.05 and .9 <= displayed <= 1.05,
                  f"Lost near contrast or cloud attenuation on {material}")
            row[material] = dict(pixels=int(mask.sum()), cloud_ratio=cloud,
                                 contrast_hdr=linear, contrast_display=displayed)
        result.append(row)
    return result


def shafts(depth, delta, display, direction):
    # Compare along the projected light axis and across it, ignoring
    # discontinuities where a pair of samples sees different receivers.
    valley = (depth >= 5) & (depth < 24)
    near = (depth > 0) & (depth < 3)
    check(near.any() and not delta[near].any() and np.all(delta >= 0),
          "Volume shadows leaked or added energy")
    count = int((display[valley] > 5).sum())
    check(count > 50000 and np.percentile(display[valley], 99) > 8, "Missing visible shafts")

    def variation(x, y):
        offset = (y, x)
        mask = valley & (abs(depth - np.roll(depth, offset, (0, 1))) < 1) & (delta > .005)
        mask[:30] = mask[-30:] = False
        mask[:, :30] = mask[:, -30:] = False
        check(mask.sum() > 10000, "Insufficient shaft support")
        return float(abs(display - np.roll(display, offset, (0, 1)))[mask].mean())

    dx, dy = np.rint(30 * direction / np.linalg.norm(direction)).astype(int)
    along, across = variation(dx, dy), variation(dy, -dx)
    check(along < .85 * across, "Missing directional structure")
    return dict(pixels=count, along=along, across=across, p99=float(np.percentile(display[valley], 99)))


def arch(ids, depth, pose, elevation, delta, display):
    eye = np.array(pose["eye_m"])
    forward = np.array(pose["target_m"]) - eye
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    up = np.cross(right, forward)
    angle = np.deg2rad(elevation)
    sun = np.array([-.8 * np.cos(angle), -.6 * np.cos(angle), np.sin(angle)])
    direction = np.array([-right @ sun, up @ sun])
    # Detect a flat skirt sticking through the left bank of the canyon.
    h, w = depth.shape
    scale = np.tan(np.deg2rad(pose["vertical_fov_deg"] * .5)) * 2/h
    y = (np.arange(w) + .5 - w/2)*right[1] + (h/2 - .5 - np.arange(h)[:, None])*up[1]
    bank = eye[1] + depth * (forward[1] + y*scale)
    skirt = int(np.count_nonzero((ids == 6) & (abs(bank + 4.75) < .002)))
    check(skirt < 500, "Planar canyon wall protrudes through the bank")
    return dict(skirt_pixels=skirt, **shafts(depth, delta, display, direction))


def controls(root, capture):
    after = read(root / "after")
    names = ("before", "after", "no-fog", "no-clouds", "no-bloom", "no-spray-light",
             "no-volume-shadows", "repeat")
    for name in names:
        folder = root / name
        report = read(folder)
        fog, bloom = name not in ("before", "no-fog"), name not in ("before", "no-bloom")
        check(all(report[key] == capture[key] for key in SCENE) and
              report["hashes"]["binary"] == capture["binary"] and report["motion_tick"] == 150 and
              not report["auto_exposure"] and report["fog"] == fog and report["bloom"] == bloom and
              report["clouds"] == (fog and name != "no-clouds") and
              report["volume_shadows"] == (fog and name != "no-volume-shadows") and
              report["spray_light"] == (fog and name != "no-spray-light"), f"Invalid control {name}")
        triple = name in ("before", "after", "no-clouds", "no-volume-shadows")
        check(len(report["views"]) == (3 if triple else 1), "Incomplete views")
        for i, row in enumerate(report["views"]):
            check(row["camera_pose"] == after["views"][i]["camera_pose"] and
                  row["exposure"] == 1 and row["exposure_samples"] == 0 and
                  row["fog_froxels"] == (160*90*48 if fog else 0) and
                  row["bloom_levels"] == (4 if bloom else 0), "Mismatched pose or inactive controls")
            for plane in ("id.u32.bin", "depth.f32.bin", "shadow.png", "contact.png", "gtao.png",
                          "normal.png", "albedo.png", "roughness.png"):
                check(sha(folder/f"view-{i}"/plane) == sha(root/"after"/f"view-{i}"/plane),
                      f"Geometry or shading changed in {name}, view {i}, {plane}")
    folders = {key: root/key/"view-0" for key in names}
    for key in ("rgb.png", "hdr.rgba16f.bin"):
        check(sha(folders["after"]/key) == sha(folders["repeat"]/key), "Fixed exposure drift")
    check(sha(folders["after"]/"hdr.rgba16f.bin") == sha(folders["no-bloom"]/"hdr.rgba16f.bin"),
          "Bloom changed scene input")
    views = []
    for index in range(3):
        off, on = (root/name/f"view-{index}" for name in ("before", "after"))
        ids = np.fromfile(on/"id.u32.bin", "<u4").reshape(SIZE)
        depth = np.fromfile(on/"depth.f32.bin", "<f4").reshape(SIZE)
        linear, displayed = hdr(on), rgb(on)
        views.append(layers(ids, depth, hdr(off), linear, rgb(off), displayed))
        if not index:
            scattering = spray(ids, linear - hdr(folders["no-spray-light"]),
                               displayed - rgb(folders["no-spray-light"]))
            shadow = clouds(ids, depth, luma(hdr(folders["no-clouds"]) - linear))
            glow = spread(ids, luma(linear), luma(displayed - rgb(folders["no-bloom"])))
            check(np.array_equal(hdr(off), hdr(folders["no-fog"])), "Unmatched fog input")
        if index == 1:
            control = root/"no-volume-shadows"/"view-1"
            beams = arch(ids, depth, after["views"][index]["camera_pose"], capture["sun_elevation_deg"],
                         luma(hdr(control)-linear), luma(rgb(control)-displayed))
            water = (ids == 2) & (depth > 10)
            gain = luma(hdr(root/"no-clouds"/"view-1")-linear)[water]
            check(gain.size > 1000 and gain.mean() > .0001, "No cloud response on distant water")
            shadow["water_mean"] = float(gain.mean())
    return dict(views=views, fixed_exposure_repeat=True, spray=scattering, clouds=shadow,
                bloom=glow, arch=beams)


def exposure(values):
    check(values.shape == (180,) and np.all(values > 0), "Invalid exposure sample")
    ev = np.log2(values)
    step = np.diff(np.r_[0., ev])
    check(np.max(abs(ev)) <= 1.35001 and step.min() >= -.03001 and step.max() <= .02001,
          "Exposure step exceeds 1.8/1.2 EV per second or range")
    for hold, sign in zip(np.split(step, 3), (1, -1, 1)):
        check(np.all(sign * hold >= -1e-6) and sign * hold.sum() > .25 and
              abs(hold[-1]) < abs(hold[0]), "Exposure stalled, reversed or failed to ease")
    return dict(end_ev=ev[59::60].tolist(), max_ev_per_second=[float(step.min()*60), float(step.max()*60)])


def motion(folder, report, pose):
    rows = report["live"]
    check(len(rows) == 64 and report["taa_reuse"]["live"] == 64, "Missing live sequence")
    shape = (64, *SIZE)
    ids = np.memmap(folder/"live-mask.u8", dtype="u1", mode="r", shape=shape)
    depth = np.memmap(folder/"live-depth.f32", dtype="<f4", mode="r", shape=shape)
    color = np.memmap(folder/"live.rgba", dtype="<u4", mode="r", shape=shape)
    steps = []
    for i, row in enumerate(rows):
        offset = np.array([0, .001*max(0, i-31), 0])
        camera = row["camera_pose"]
        check(all(np.allclose(camera[key], np.array(pose[key])+offset, atol=1e-6, rtol=0)
                  for key in ("eye_m", "target_m")) and
              camera["vertical_fov_deg"] == pose["vertical_fov_deg"] and camera["far_m"] == pose["far_m"] and
              np.isfinite(depth[i]).all() and np.array_equal(depth[i] >= 1024, ids[i] == 11) and
              row["motion_tick"] == 151+i and row["exposure_samples"] == 4096 and
              row["far_pixels"] == np.count_nonzero(depth[i] >= 1024) > 1000 and
              row["active_bands"] == np.count_nonzero(ids[i] == 9) > 1000 and
              row["active_spray"] == np.count_nonzero(ids[i] == 10) > 1000, "Invalid live trace")
        if i:
            swapped = (ids[i-1] == 10) != (ids[i] == 10)
            steps.append(int(np.count_nonzero(swapped & (((color[i-1] ^ color[i]) & 0xffffff) != 0))))
    check(min(steps) > 100, "Frozen live spray")
    return dict(min_changed_spray_pixels=min(steps), hold_frames=32, pan_mm=32)


def direct_spray(root, reference):
    run = read(root)
    check(run["mode"] == "atmosphere-pair" and run["validation"] and
          run["errors"] == run["warnings"] == run["sync"] == 0 and
          run["binary"] == reference["binary"] and not run["gi"] and
          all(run[k] == reference[k] for k in SCENE if k != "gi"), "Invalid direct pair")
    on, off = root/"after", root/"no-spray-light"
    for folder in (on, off):
        report = read(folder)
        row = report["views"][0]
        check(not report["gi"] and row["gi_pixels"] == 0 and report["fog"] and
              report["spray_light"] == (folder == on) and row["exposure"] == 1 and
              report["motion_tick"] == 150 and row["camera_pose"] == read(on)["views"][0]["camera_pose"],
              "Invalid direct spray control")
    a, b = on/"view-0", off/"view-0"
    for plane in ("id.u32.bin", "depth.f32.bin", "shadow.png", "contact.png", "gtao.png"):
        check(sha(a/plane) == sha(b/plane), "Mismatched direct spray geometry")
    ids = np.fromfile(a/"id.u32.bin", "<u4").reshape(SIZE)
    return spray(ids, hdr(a)-hdr(b), rgb(a)-rgb(b))


def measure(pair, test, direct, near):
    capture, sequence = read(pair), read(test)
    for run, mode in ((capture, "atmosphere-pair"), (sequence, "atmosphere-test")):
        check(run["mode"] == mode and run["validation"] and run["samples"] == 1 and
              (run["height"], run["width"]) == SIZE and run["sync"] == run["warnings"] == run["errors"] == 0
              and all(run[k] for k in ("gi", "contact_shadows", "horizon", "bloom", "fog", "clouds", "spray_light")),
              f"Invalid capture {mode}")
    check(capture["binary"] == sequence["binary"] and all(capture[k] == sequence[k] for k in SCENE)
          and not capture["auto_exposure"] and sequence["auto_exposure"], "Mismatched runs")
    data = sequence["adaptation"]
    check(len(data) == 180 and all(r["motion_tick"] == 214 and r["exposure_samples"] == 4096 and
          r["camera_pose"] == data[60 * (i // 60 % 2)]["camera_pose"] for i, r in enumerate(data)) and
          data[0]["camera_pose"] != data[60]["camera_pose"], "Invalid exposure trajectory")
    return dict(binary=capture["binary"], direct=direct_spray(direct, capture), **controls(pair, capture),
                foreground=near_materials(near, capture["binary"]),
                spray_over_sky=beneath(pair, capture), direct_over_sky=beneath(direct, read(direct)),
                exposure=exposure(np.array([r["exposure"] for r in data])),
                live=motion(test, sequence, read(pair/"after")["views"][0]["camera_pose"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("pair", "test", "direct", "near", "out"):
        parser.add_argument("--"+arg, type=Path, required=True)
    args = parser.parse_args()
    result = measure(args.pair, args.test, args.direct, args.near)
    save(args.out, result)
    print(json.dumps(result, indent=2, allow_nan=False))
