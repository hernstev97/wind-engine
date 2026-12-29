#!/usr/bin/env python3
"""Check hydraulic readbacks, projected coverage, the moving film pair and timed frames."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from gpu_timing import FOG_P95_LIMIT, partition
from post_budget import P50_LIMIT, P95_LIMIT, post_median
from setup_deps import require
from wind_eyes import shimmer, heatmap


def read(folder):
    return json.loads((folder/"report.json").read_text())


def plane(folder, name="id", fmt="u32", view=0):
    return np.fromfile(folder/f"view-{view}"/f"{name}.{fmt}.bin",
                       "<u4" if fmt == "u32" else "<f4").reshape(1080, 1920)


def rgb(folder, name="rgb", view=0):
    return np.asarray(Image.open(folder/f"view-{view}"/f"{name}.png"))[:, :, :3]


def field(folder, name="details"):
    a = np.fromfile(folder/f"{name}.f32", "<f4").reshape(238, 238, 4)
    require(np.isfinite(a).all(), f"Nonfinite {name} field")
    return a


def foam(root):
    masses, centers = [], []
    y, x = np.indices((238, 238))*.04
    for tick in (0, 30, 42):
        a = field(root/f"tracer-{tick}")[:, :, 0]
        require(a.sum() > 0, "Missing tracer")
        masses.append(float(a.sum()))
        centers.append(float((a*x).sum()/masses[-1]))
    distance, cover = centers[1]-centers[0], masses[-1]/masses[0]
    require(abs(distance-.5) <= .04 and .45 <= cover <= .55, "Advection or decay")
    dry_pixels = 0
    for folder in ("main", "prior", "rocks", "open", "ledge", "no-foam"):
        a = field(root/folder)[:, :, 0]
        wet = field(root/folder, "shore")[:, :, 1] > 0
        require(not a[~wet].any() and a.min() >= 0 and a.max() <= 1, "Foam outside water")
        for path in (root/folder).glob("view-*"):
            view = int(path.name.split("-")[-1])
            water = plane(root/folder, view=view) == 2
            foam_pixels = water & (rgb(root/folder, "albedo", view)[:, :, 0] > 0)
            bed = plane(root/folder, "opaque-depth", "f32", view)
            surface = plane(root/folder, "depth", "f32", view)
            dry_pixels += int((foam_pixels & ~(bed > surface)).sum())
    require(dry_pixels == 0, "Foam without a positive water column")
    require(not field(root/"no-foam")[:, :, 0].any(), "Foam active in control")
    # Same reach around the central boulder and its wake, excluding the common banks.
    region = (x > 1) & (x < 6) & (abs(y-4.74) < 1)
    rock, free = [field(root/f)[:, :, 0] for f in ("rocks", "open")]
    ratio = float(rock[region].sum()/max(free[region].sum(), 1e-6))
    require(ratio >= 3 and rock.sum() >= 3*free.sum() > 0 and rock[region].sum() > 50,
            "No rock response")
    # Actual shader coverage after wet clipping, projected onto visible RGB pixels.
    # A summed-area query excludes every source pixel in the 101x101 neighbourhood.
    water = plane(root/"main", view=1) == 2
    amount, source, _ = rgb(root/"main", "albedo", 1).transpose(2, 0, 1)
    seed = water & (source > 0)
    require(seed.sum() > 1000, "No source pixels")
    visible = water & (amount > 100) & (rgb(root/"main", view=1).mean(2) > 60)
    integral = np.pad(seed, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
    reach = 0
    for r in range(50, 401, 10):
        d = 2*r+1
        counts = integral[d:, d:]+integral[:-d, :-d]-integral[d:, :-d]-integral[:-d, d:]
        if (visible[r:-r, r:-r] & (counts == 0)).sum() < 100:
            break
        reach = r
    require(reach >= 50, "Short foam trail")
    return dict(travel_m=distance, remaining=cover, dry_cells=0, dry_pixels=dry_pixels, boulder_ratio=ratio,
                whole_reach_ratio=float(rock.sum()/free.sum()), wake_lower_bound_px=reach)


def falls(root):
    def states(name):
        folder = root/name
        columns = np.fromfile(folder/"particles.f32", "<f4").reshape(5, 250000, 2)
        jet, launch = np.fromfile(folder/"flights.f32", "<f4").reshape(2, 250000, 4)
        ids = columns[2, :, 0]
        order = np.argsort(ids)
        require(np.array_equal(ids[order], np.arange(len(order))), "Lost or duplicated mass")
        require(np.array_equal(columns[2, order, 1] == 0, jet[:, 3] > 0), "Double counted mass")
        return jet, launch, columns[1, order]
    jet, launch, velocity = states("main")
    prior, _, prev_v = states("prior")
    new = (jet[:, 3] > 0) & (prior[:, 3] <= 0) & (abs(jet[:, 0]-4.74) < .04)
    require(new.sum() > 100 and np.array_equal(velocity[new], launch[new, :2]), "Launch momentum")
    change = np.linalg.norm(prev_v[new]-velocity[new], axis=1)
    require(np.median(change) < .25, "Lip speed discontinuity")
    returned = (prior[:, 3] > 0) & (jet[:, 3] < 0)
    require(returned.sum() > 100, "No re-entry")
    jet, launch, _ = states("ledge")
    # Independent analytical time and range for the 3 m step. Use the core
    # of the stream, excluding the bank and the loaded pool corners.
    land = (jet[:, 3] < 0) & (abs(jet[:, 1]-4.74) < 1)
    require(land.sum() > 1000, "Too few impacts")
    t = np.sqrt(6/9.80665)
    residual = abs(jet[land, 0]-4.74-launch[land, 0]*t)
    require(residual.max() <= .04 and abs(np.median(launch[land, 3])-t) < .01, "Ballistic range")
    height_error = abs(jet[land, 2]-launch[land, 2]+.5*9.80665*launch[land, 3]**2)
    require(height_error.max() < .003, "Gravity mismatch")
    ids = plane(root/"main")
    # Contiguous central columns across the crest. Measure the intervening
    # gap between the last water pixel and the first visible ribbon.
    y = np.arange(1080)[:, None]
    # Exclude separate upstream rock steps above the 3 m cliff.
    start = ((ids == 9) & (y > 420)).argmax(0)
    last = np.where((ids == 2) & (y < start), y, -1).max(0)
    middle = (np.arange(1920) > 880) & (np.arange(1920) < 1040)
    gaps = (start-last-1)[middle & (last >= 0) & (start > 0)]
    require(len(gaps) == middle.sum() and gaps.max() <= 2, "Lip gap")
    for name in ("main", "unblocked", "blocked", "no-falls"):
        ids = plane(root/name)
        mask = (ids == 9) | (ids == 10)
        if name in ("blocked", "no-falls"):
            require(not mask.any(), "Occluded or disabled spray")
        if name == "unblocked":
            require(min((ids == 9).sum(), (ids == 10).sum()) > 1000, "Vacuous occlusion")
        opaque = plane(root/name, "opaque-depth", "f32")
        z = plane(root/name, "depth", "f32")
        require(not (mask & (opaque > 0) & (z > opaque)).any(), "Behind opaque depth")
    return dict(launches=int(new.sum()), returned=int(returned.sum()), mass_ids=250000,
                median_delta_v_m_s=float(np.median(change)), lip_max_px=int(gaps.max()),
                impact_median_s=float(np.median(launch[land, 3])), impact_p95_m=float(np.percentile(residual, 95)),
                impact_max_m=float(residual.max()), occluded_px=0)


def optics(root):
    # The roughness debug byte carries the caustic contrast multiplier.
    contrast = []
    for name in ("clean", "silt"):
        folder = root/name
        water = plane(folder) == 2
        k = rgb(folder, "roughness")[:, :, 0]/255
        z = plane(folder, "opaque-depth", "f32") - plane(folder, "depth", "f32")
        for d in (1, .1):
            area = water & (abs(z-d) < .01)
            require(area.sum() > 10000, "Missing depth slab")
            contrast.append(float(np.median(k[area])))
    drift = max(abs(np.log(contrast[0])), abs(np.log(contrast[1]))/.1)
    require(drift <= .035 and abs(contrast[2]-.5) < .025 and abs(contrast[3]-.93) < .025, "Contrast")
    s = rgb(root/"main", "albedo")[:, :, 2][plane(root/"main") == 2]
    require(min((s < 20).sum(), (s > 210).sum()) > 1000, "Missing simultaneous concentrations")
    return dict(clear_drift=float(drift), deep=contrast[2], shallow=contrast[3])


def river(root):
    main = root/"main"
    rocks = read(main)["river_rocks"]
    names = {r["asset"] for r in rocks}
    require(names == {"boulder_01", "namaqualand_boulder_03", "namaqualand_boulder_04",
                      "namaqualand_boulder_06", "rock_07", "rock_09"} and
            {r["lod"] for r in rocks} == {0, 1, 2} and not read(root/"open")["river_rocks"],
            "Incomplete river scan set or contaminated open control")
    moved = read(root/"moved")["river_rocks"]
    shift = np.subtract(moved[0]["center_m"], rocks[0]["center_m"])
    require(np.allclose(shift, [0, .83, 0]) and moved[1:] == rocks[1:], "Wrong rock edit")
    ids = plane(main, view=1)
    wet = rgb(main, "wetness", 1)[:, :, 0][ids == 6]
    require(min((wet > 192).sum(), (wet < 16).sum()) > 10000, "Missing wet or dry rock")
    # Use the actual foam coverage before lighting. Exclude silhouettes
    # so new rock textures cannot pass the detail test on their own.
    amount = rgb(main, "albedo", 1)[:, :, 0].astype(np.int16)
    interior = (ids[:, 1:] == 2) & (ids[:, :-1] == 2)
    edges = int(((abs(np.diff(amount, axis=1)) > 50) & interior).sum())
    require(edges > 10000, "Missing fine foam structure")
    return dict(instances=len(rocks), wet_rock_px=int((wet > 192).sum()),
                dry_rock_px=int((wet < 16).sum()), foam_edges=edges)


def spray_trails(frames, masks):
    """Test bright residue on dark rock after a droplet or mist leaves."""
    tested = bad = 0
    for i in range(1, len(frames)-4):
        # Exclude moving water, renewed spray and uncertain silhouettes.
        left = (masks[i-1] == 10) & (masks[i] == 6)
        y, x = np.nonzero(left)
        clear = (masks[i+1:i+5, y, x] == 6).all(0)
        values = frames[i-1:i+5, y, x, :3].astype(np.int16).mean(2)
        ref = values[-2:].mean(0)
        dark = clear & (ref < 80) & (abs(values[-1]-values[-2]) < 6) & (values[0] > ref+20)
        tested += int(dark.sum())
        bad += int((dark & (values[1] > ref+20) & (values[2] > ref+20)).sum())
    require(tested > 100, "No spray leaving dark rock")
    require(bad == 0, f"Persistent spray residue on dark rock: {bad}/{tested}")
    return dict(departures=tested, persistent=bad)


def proof(root):
    a = read(root)
    require(a["validation"] and not any(a[k] for k in ("errors", "warnings", "sync")), "Validation")
    require(read(root/"main")["revision"] != read(root/"moved")["revision"], "Stale edit")
    changed = {}
    for name in ("moved", "no-foam", "no-falls", "clear"):
        delta = np.abs(rgb(root/"main").astype(int)-rgb(root/name)).max(2)
        changed[name] = int((delta >= 16).sum())
        require(changed[name] >= 1000, f"No visible {name} delta")
    return dict(foam=foam(root), falls=falls(root), optics=optics(root), river=river(root), changed=changed)


def black_reversals(frames):
    """Count repeated one-frame black dropouts at a fixed camera, before encoding."""
    count = np.zeros(frames.shape[1:3], dtype=np.uint16)
    turns = np.zeros_like(count)
    consecutive = np.zeros_like(count)
    longest = np.zeros_like(count)
    previous = middle = None
    for frame in frames:
        # Integer Rec. 709 luma, in 1/256 code values.
        current = frame[:, :, :3].astype(np.uint16) @ np.array([54, 183, 19], dtype=np.int32)
        if previous is not None:
            # Require opposite signs and a full step on both sides.
            low, high = np.minimum(previous, current), np.maximum(previous, current)
            turn = (middle >= high+50*256) | (low >= middle+50*256)
            turns += turn
            consecutive = (consecutive+1)*turn
            np.maximum(longest, consecutive, out=longest)
            count += (middle < 12*256) & (previous >= 150*256) & (current >= 150*256)
        previous, middle = middle, current
    peak = int(count.max())
    y, x = np.unravel_index(count.argmax(), count.shape)
    require(peak < 3, f"Repeated black dropout at ({x},{y}): {peak}")
    y, x = np.unravel_index(turns.argmax(), turns.shape)
    require(turns.max() < 20, f"Repeated silhouette reversal at ({x},{y}): {turns.max()}")
    # Sixteen consecutive alternating frames at 60 fps (14 interior extrema).
    flicker = int((longest >= 14).sum())
    require(flicker == 0, f"Sustained 30 Hz alternation at {flicker} pixels")
    return dict(total=int(count.sum()), worst_pixel=peak, peak_turns_50=int(turns.max()),
                flicker_30hz_px=flicker, longest_alternation=int(longest.max()))


def foam_recurrence(channel):
    """Measure repeat motion after removing the static image at each pixel."""
    luma = channel[..., :3] @ np.array([.2126, .7152, .0722], dtype=np.float32)
    luma -= luma.mean(axis=0)
    power = float(np.mean(luma*luma))
    require(power > 1, "Inactive foam channel")
    # Test the former shared reset and multiples, including a full chart.
    recurrence = {str(t): float(np.mean(luma[t:]*luma[:-t])) / power
                  for t in (10, 15, 20, 30, 60)}
    require(max(recurrence.values()) < .25, f"Repeating foam pattern: {recurrence}")
    return recurrence


def temporal(root, control, output):
    a, b = read(root), read(control)
    require(a["taa_frames"] == 539 and b["taa_frames"] == 0 and a["samples"] == b["samples"] == 1,
            "Missing continuous native TAA or mismatched control")
    path = np.array(a["trajectory"])[:, :2]
    require(np.array_equal(path, np.array(b["trajectory"])[:, :2]) and
            np.array_equal(path[:, 0], np.arange(480)) and np.all(path[120:360, 1] == 0)
            and np.all(np.diff(path[:121, 1]) < 0) and np.all(np.diff(path[359:, 1]) > 0),
            "Wrong pan/hold/return")
    frames = [np.memmap(f/"frames.rgba", "u1", "r").reshape(480, 720, 1280, 4)
              for f in (root, control)]
    masks = [np.memmap(f/"mask.u8", "u1", "r").reshape(240, 720, 1280)
             for f in (root, control)]
    counts, ratios = [], []
    for i in range(240):
        t = i+120
        common = (masks[0][i] == 2) & (masks[1][i] == 2)
        interior = common[:-1, :-1] & common[1:, :-1] & common[:-1, 1:]
        y, x = np.nonzero(interior[::2, ::2])
        y, x = 2*y, 2*x
        moved = np.max(abs(frames[1][t, y, x, :3].astype(np.int16)-frames[1][t-1, y, x, :3]), 1) >= 3
        y, x = y[moved], x[moved]
        counts.append(len(y))
        require(len(y) >= 1000, "Insufficient moving water")

        def detail(image):
            c = image[y, x, :3].astype(np.int16)
            return abs(c-image[y+1, x, :3]).mean()+abs(c-image[y, x+1, :3]).mean()

        ratios.append(float(detail(frames[0][t])/detail(frames[1][t])))
    ratio = float(np.median(ratios))
    require(.85 <= ratio < 2, f"Water sharpness {ratio}")
    score, stats = shimmer(frames[0][156:172, :, :, :3])
    if output:
        heatmap(score, stats).save(output/"shimmer.png")
    # Fixed left channel below the boulder during the four-second hold.
    recurrence = foam_recurrence(frames[0][120:360, 340:660:2, 8:430:2])
    return dict(median_ratio=ratio, frames=len(ratios), min_pixels=min(counts),
                foam_recurrence=recurrence,
                shimmer_including_motion=stats, ratios=ratios,
                black_reversals=black_reversals(frames[0][120:360]))


def performance(path):
    r = read(path)
    require(r["mode"] == "benchmark" and r["frames"] == 2101 and r["taa_frames"] == 2100 and
            r["width"] == 1920 and r["height"] == 1080 and r["samples"] == 1 and
            not r["validation"] and r["budget_checks"] >= 2100 and r["active_bands"] > 1000 and
            r["active_foam"] > 100 and r["setup_calls"] > 0, "Inactive or incomplete timing run")
    samples = np.asarray(r["timings_ms"])
    require(samples.shape == (1800, 8) and np.isfinite(samples).all() and (samples > 0).all(),
            "Invalid samples")
    gi = np.asarray(r["gi_ms"])
    require(r["gi"] and gi.shape == (1800,) and np.isfinite(gi).all() and (gi > 0).all(),
            "Inactive or incomplete GI pass")
    contacts = np.asarray(r["contact_ms"])
    require(contacts.shape == gi.shape and np.isfinite(contacts).all() and (contacts > 0).all(),
            "Inactive or incomplete contact pass")
    # Water already includes SPH, snapshot, surface and reflection. Include
    # only the remainder of cull, and count the full-frame resolve once.
    fog = partition(samples[:, 1], [r["cull_ms"], r["resolve_ms"], gi, contacts,
                                    *samples[:, [2, 3, 6, 7]].T], r["fog_ms"], r["fog"])
    scene = float(np.sort(samples[:, 6] + r["resolve_ms"])[1709])
    combined = float(np.sort(contacts + samples[:, 7])[1709])
    gi_p95 = float(np.sort(gi)[1709])
    post = r["post_breakdown_ms"]
    parts = np.asarray([post[key] for key in ("gtao", "compose", "taa_display")])
    require(parts.shape == (3, 1800) and np.all(parts > 0) and
            np.allclose(parts.sum(0), samples[:, 3], rtol=0, atol=1e-8), "Post timing mismatch")
    median_ms = post_median(samples[:, 3])
    limits = dict(frame_ms=16.67, gpu_ms=8, water_ms=3.5, post_ms=P95_LIMIT, prepare_ms=3,
                  compute_ms=3.5, opaque_ms=1.8, shadows_ms=1.1)
    p = {name: float(np.sort(a)[1781 if name == "frame_ms" else 1709])
         for name, a in zip(limits, samples.T)}
    result = {k: r[k] for k in ("fps", "headroom", "heap", "peak_bytes", "active_bands", "active_foam")}
    spikes = int((samples[:, 0] > 33.33).sum())
    passed = (combined <= 1.2 and gi_p95 <= 1.2 and fog <= FOG_P95_LIMIT and
              scene <= 1.8 and median_ms <= P50_LIMIT and
              all(p[k] <= v for k, v in limits.items()) and spikes < 2 and r["fps"] >= 100 and
              r["heap"] == 0 and r["headroom"] >= 2**30 and r["peak_bytes"] <= 4*2**30)
    return dict(**result, **p, scene_ms=scene, post_p50_ms=median_ms, shadow_contact_ms=combined,
                gi_ms=gi_p95, fog_ms=fog, spikes=spikes, passed=passed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--timings", type=Path, nargs=3)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    root = args.root
    if args.out:
        args.out.mkdir(parents=True, exist_ok=True)
    require(len({read(root/f)["binary"] for f in ("proof", "movie", "--no-taa")}) == 1,
            "Mixed executables")
    result = proof(root/"proof")
    result["taa"] = temporal(root/"movie", root/"--no-taa", args.out)
    if (root/"demo").exists():
        demo = read(root/"demo")
        require(demo["mode"] == "demo" and demo["binary"] == read(root/"movie")["binary"],
                "Mismatched demo")
        images = np.memmap(root/"demo"/"frames.rgba", "u1", "r").reshape(480, 720, 1280, 4)
        result["demo_black_reversals"] = black_reversals(images[240:])
        masks = np.memmap(root/"demo"/"mask.u8", "u1", "r").reshape(240, 720, 1280)
        result["spray"] = spray_trails(images[240:], masks)
    if args.timings:
        require(len({p.resolve() for p in args.timings}) == 3 and
                len({read(p)["binary"] for p in args.timings}) == 1, "Mixed or duplicate runs")
        result["performance"] = [performance(f) for f in args.timings]
    print(json.dumps(result, indent=2, allow_nan=False))
    if not all(r["passed"] for r in result.get("performance", [])):
        raise SystemExit(4)


if __name__ == "__main__":
    main()
