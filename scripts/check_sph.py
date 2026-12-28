#!/usr/bin/env python3
"""Independent closed-basin and GPU timestamp gates for WIND-24."""
import json
from pathlib import Path
import sys

import numpy as np
from PIL import Image, ImageDraw

from check_overwash import Shot, check, lattice, timings
from setup_deps import require
from wind_eyes import png, sheet

TIERS = {64000: (.084, 1.2), 128000: (.062, 2.), 250000: (.045, 3.5)}
STAGES = ("hash", "sort", "density", "integration", "contact", "reconstruction")


def report(root):
    return json.loads((root / "report.json").read_text())


def density(root, meta):
    count = meta["particles"]
    radius, _ = TIERS[count]
    x, v, ids, bed, hits = np.fromfile(root/"impact/particles.f32", "<f4").reshape(5, count, 2)
    require(np.array_equal(np.sort(ids[:, 0]), np.arange(count)) and
            np.isfinite(x + v + ids + bed + hits).all(), "missing or corrupt particle")
    cells = (x * (np.float32(1)/np.float32(radius))).astype(int)
    key = cells[:, 0] + cells[:, 1]*1024
    require((np.diff(key) >= 0).all(), "hash order")
    # Brute force without grid ranges. Includes the focal particle itself.
    errors = []
    for i in np.linspace(0, count-1, 49, dtype=int):
        r2 = np.square((x-x[i])/radius).sum(axis=1)
        w = np.maximum(0, 1-r2)**3
        h = w.sum(dtype=float)*4*meta["particle_m3"]/(count*np.pi*radius**2)
        errors.append(abs(h-ids[i, 1]))
    require(max(errors) < 1e-5, "incomplete poly6 neighbourhood")
    return float(max(errors))


def shoreline(root, label):
    view = Shot(root/label)
    # First water pixel touching the camera-facing ledge, across its full
    # central span. Exclude the silhouette and fail on missing rock/water.
    x = np.arange(815, 1340)
    y = 1080 - (view.ids[::-1, x] == 6).argmax(axis=0)
    require((y < 1080).all() and (view.ids[y, x] == 2).all(), "broken contact")
    z = view.points(y, x)[:, 2]*1000
    # Reject local height kinks relative to the chord across 24 pixels.
    return float(np.percentile(abs(z[12:-12] - (z[:-24]+z[24:])*.5), 95))


def film_edges(root):
    # A smooth depth intersection can still hide a sawtooth film on the
    # exposed bank. Compare each land pixel with its two neighbours along
    # each axis, excluding the actual land/water and sky silhouettes.
    result = {}
    regions = ((100, 10, 1880, 264), (768, 410, 1465, 845), (2, 370, 310, 795))
    for label in ("crest", "exposed", "late", "settled"):
        view = Shot(root/label)
        land = np.isin(view.ids, [1, 6])
        wet = view.channel("wetness")
        spikes = np.zeros_like(land)
        for axis in (0, 1):
            a, b = [np.roll(wet, n, axis=axis) for n in (-2, 2)]
            inside = land & np.roll(land, -2, axis=axis) & np.roll(land, 2, axis=axis)
            spikes |= inside & (abs(wet-.5*(a+b)) > .08)
        counts = [int(spikes[y:b, x:r].sum()) for x, y, r, b in regions]
        result[label] = dict(zip(("back_wall", "ledge", "round_bank"), counts))
        require(max(counts) < 400 and sum(counts) < 600, f"jagged film at {label}: {counts}")
        if label == "settled":
            strong = int((land & (wet > .55)).sum())
            require(strong < 100 and sum(counts) < 100, "persistent shoreline patches")
            result[label]["strong_pixels"] = strong
    return result


def vectors(root, velocity, bed):
    image = Image.new("RGB", (952, 952), "#123445")
    draw = ImageDraw.Draw(image)
    for y, x in zip(*np.where(bed > 0)):
        draw.rectangle((4*x, 948-4*y, 4*x+3, 951-4*y), fill="#68747a")
    for j in range(2, 238, 4):
        for i in range(2, 238, 4):
            vx, vy = velocity[j, i]
            speed = np.hypot(vx, vy)
            if speed < .05:
                continue
            x, y = 4*i, 948-4*j
            tip = (x+12*vx, y-12*vy)
            draw.line(((x, y), tip), "#52dece", 2)
            draw.ellipse((tip[0]-1, tip[1]-1, tip[0]+1, tip[1]+1), fill="#ffca79")
    image.save(root/"vectors.png")


def physical(root, reference):
    meta = report(root)
    require(meta["mode"] == "proof" and meta["width"] == 1920 and meta["height"] == 1080 and
            meta["budget_checks"] >= meta["frames"] and meta["peak_bytes"] <= 4*1024**3, "proof configuration")
    require(meta["particles"] in TIERS and meta["physics"]["relative_error"] == 0 and
            abs(meta["particle_m3"] / meta["physics"]["initial_m3"]-1) < 1e-6 and
            meta["contacts"] > 0 and meta["max_slip_m_s"] > .1 and
            meta["fastest_m_s"] > 1 and meta["max_render_error"] < .05, "particle audit")
    result = check(root, particles=True)
    dx, x, y = lattice(238)
    velocity = np.fromfile(root/"impact/flow.f32", "<f4").reshape(238, 238, 4)
    impact = Shot(root/"impact", 2)
    vectors(root, velocity[:, :, :2], impact.field[:, :, 0])
    arms = [float(np.median(velocity[(abs(x+.7) < .15) & (abs(y-sign) < .18), 1])*sign)
            for sign in (-1, 1)]
    require(min(arms) > .2 and velocity[:, :, 2].max() > 5000, "missing split or pressure")
    rest = Shot(root/"settled")
    eta = rest.field[:, :, :2].sum(axis=2)
    region = (abs(x+2) < .8) & (abs(y-1) < 1)
    slope = np.stack(np.gradient(eta, dx), axis=-1)[region]
    normal = np.column_stack((-slope, np.ones(len(slope))))
    normal /= np.linalg.norm(normal, axis=1)[:, None]
    variance = float(normal.var(axis=0).sum())
    require(rest.tick == 600 and (rest.field[:, :, 1][region] > .2).all() and
            variance < .0004, "unsettled particle bumps")
    result.update(particle_m3=meta["particle_m3"], max_render_error=meta["max_render_error"],
                  density_error_m=density(root, meta), normal_variance=variance,
                  contacts=meta["contacts"], split_m_s=arms, slip_m_s=meta["max_slip_m_s"])
    if meta["particles"] == 250000:
        result["film_edges"] = film_edges(root)
        require(report(reference)["side"] == 80, "missing WIND-16 control")
        for label in ("exposed", "late"):
            a, b = Shot(reference/label), Shot(root/label)
            require(a.pose == b.pose and a.tick == b.tick and a.revision == b.revision, "edge pose")
            old, new = shoreline(reference, label), shoreline(root, label)
            require(new < .8 * old, "unsmoothed ledge")
            result[label+"_edge_mm"] = [old, new]
        cells = []
        for label, box in (("exposed", (980, 704)), ("late", (1180, 687))):
            for folder, name in ((reference, "80 x 80"), (root, "250k")):
                u, v = box
                crop = png(folder/label/"view-0/rgb.png").crop((u, v, u+144, v+96))
                cells.append((name+" / "+label, crop.resize((576, 384), Image.Resampling.NEAREST), str(box)))
        for label, box in (("crest", (1550, 99)), ("late", (58, 619))):
            for folder, name in ((reference, "80 x 80"), (root, "250k")):
                u, v = box
                crop = png(folder/label/"view-0/wetness.png").crop((u, v, u+144, v+96))
                cells.append((name+" / "+label+" film", crop.resize((576, 384), Image.Resampling.NEAREST), str(box)))
        for channel in ("rgb", "normal"):
            crop = png(root/f"settled/view-0/{channel}.png").crop((1400, 325, 1544, 421))
            cells.append(("250k / settled / "+channel, crop.resize((576, 384), Image.Resampling.NEAREST), "tick 600"))
        sheet("WIND-24   /   400%", "Same camera and tick per pair   /   144 x 96 source pixels",
              cells, 2, (576, 384)).save(root/"edge_loupe.png")
    return result


def performance(folder, proof):
    data = report(folder)
    count = proof["particles"]
    require(data["particles"] == count and "RTX 4070 Ti" in data["device"], "wrong device or tier")
    require(not data["taa"] or data["taa_frames"] >= 2096, "inactive temporal pass")
    row = timings(folder, proof, samples_per_pixel=1 if data["taa"] else 4)
    row["taa"] = data["taa"]
    stages = np.asarray(data["stages_ms"])
    compute = np.asarray(data["timings_ms"])[:, 2]
    require(stages.shape == (1800, 6) and np.isfinite(stages).all() and stages.min() > 0 and
            np.allclose(stages.sum(axis=1), compute, atol=1e-6), "stage accounting")
    row["stages"] = dict(zip(STAGES, np.sort(stages, axis=0)[1709].tolist()))
    row["water_limit_ms"] = TIERS[count][1]
    row["pass"] = (100 <= row["fps"] < float("inf") and row["gpu_ms"] <= 8 and
                   row["water_ms"] <= row["water_limit_ms"] and row["opaque_ms"] <= 1.8 and
                   row["prepare_ms"] <= 3 and row["peak_bytes"] <= 4*1024**3 and
                   row["frame_p99_ms"] <= 16.67 and row["over_33ms"] <= 1)
    return row


if __name__ == "__main__":
    proof, grid, *runs = map(Path, sys.argv[1:])
    require(len(runs) in (0, 3) and len({p.resolve() for p in runs}) == len(runs), "need three starts")
    result = physical(proof, grid)
    result["timings"] = [performance(path, report(proof)) for path in runs]
    require(len({row["taa"] for row in result["timings"]}) <= 1, "mixed AA settings")
    print(json.dumps(result, indent=2))
    if not all(row["pass"] for row in result["timings"]):
        sys.exit(4)
