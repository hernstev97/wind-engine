#!/usr/bin/env python3
"""Independent depth, ID, material and hydraulic oracles for rendercheck overwash."""
import json
from pathlib import Path
import sys

import numpy as np

from setup_deps import require
from wind_eyes import crop_edge, png, sheet, xray

H, W = 1080, 1920


def lattice(side):
    require(side in (80, 238), "unknown overwash resolution")
    spacing = 9.48 / (side - 1)
    y, x = (np.indices((side, side)) - (side-1)/2) * spacing
    return spacing, x, y


class Shot:
    def __init__(self, path, index=0):
        self.path = path / f"view-{index}"
        report = json.loads((path/"report.json").read_text())
        self.pose = report["views"][index]["camera_pose"]
        self.tick = report["motion_tick"]
        self.revision = report["revision"]
        self.wet = report["wetness"]
        require(report["samples"] == 1 and not report["wind"] and not report["meniscus"], "wrong capture mode")
        self.ids = np.fromfile(self.path/"id.u32.bin", "<u4").reshape(H, W)
        self.depth = np.fromfile(self.path/"depth.f32.bin", "<f4").reshape(H, W)
        count = (path/"field.f32").stat().st_size
        side = 238 if count == 238**2 * 16 else 80
        self.field = np.fromfile(path/"field.f32", "<f4").reshape(side, side, 4)
        self.eye = np.array(self.pose["eye_m"])
        f = np.array(self.pose["target_m"]) - self.eye
        self.f = f / np.linalg.norm(f)
        right = np.cross(self.f, [0, 0, 1])
        self.right = right / np.linalg.norm(right)
        self.up = np.cross(self.right, self.f)
        self.scale = H / (2*np.tan(np.deg2rad(self.pose["vertical_fov_deg"]/2)))

    def rays(self, y, x):
        return (self.f + ((x+.5-W/2)/self.scale)[:, None]*self.right
                - ((y+.5-H/2)/self.scale)[:, None]*self.up)

    def points(self, y, x):
        return self.eye + self.rays(y, x)*self.depth[y, x, None]

    def channel(self, name):
        return np.asarray(png(self.path/(name+".png")))[:, :, 0].astype(float)/255


def projection(view, field):
    # Project CPU triangles before looking at GPU depth. Sample interior
    # pixel centres, intersect their rays with the full precision planes.
    N = len(field)
    DX, X, Y = lattice(N)
    bed, d = field[:, :, 0], field[:, :, 1]
    vertices = np.stack((X, Y, bed+d), axis=-1).reshape(-1, 3)
    a = np.arange(N*N).reshape(N, N)[:-1, :-1].ravel()
    tri = (a[:, None, None] + [[0, 1, N+1], [0, N+1, N]]).reshape(-1, 3)
    tri = tri[(d.ravel()[tri] > .01).all(axis=1)]
    p, q, r = vertices[tri].transpose(1, 0, 2)
    normal = np.cross(q-p, r-p)
    errors = []
    for weights in ((1/3, 1/3, 1/3), (.6, .2, .2), (.2, .6, .2), (.2, .2, .6)):
        v = weights[0]*p + weights[1]*q + weights[2]*r - view.eye
        z = v @ view.f
        x = np.floor(W/2 + (v @ view.right)*view.scale/z).astype(int)
        y = np.floor(H/2 - (v @ view.up)*view.scale/z).astype(int)
        i = np.where((z > .1) & (x > 0) & (x < W-1) & (y > 0) & (y < H-1))[0]
        inner = np.logical_and.reduce([view.ids[y[i]+j, x[i]+k] == 2
                                       for j, k in [(0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)]])
        i = i[inner]
        ray = view.rays(y[i], x[i])
        dist = ((p[i]-view.eye)*normal[i]).sum(1) / (ray*normal[i]).sum(1)
        cpu = view.eye + ray*dist[:, None]
        u, v = ((cpu-p[i])[:, :2]/DX).T
        inside = (np.minimum(u, v) > .02) & (np.maximum(u, v) < .98) & (
            np.where(q[i, 1] == p[i, 1], u-v, v-u) > .02)
        gpu = view.points(y[i], x[i])
        errors.extend(zip((y[i]*W+x[i])[inside], np.abs(cpu[:, 2]-gpu[:, 2])[inside]*1000))
    unique = dict(errors)
    require(len(unique) >= 1000, "too few distinct water pixels")
    return len(unique), float(np.percentile(list(unique.values()), 95))


def displaced(root):
    a, b = [Shot(root/name, 2) for name in ("impact", "moved")]
    require(a.pose == b.pose and a.revision != b.revision and a.tick == b.tick == 36, "bad rock edit")
    y, x = np.where((a.ids == 2) & (b.ids == 2))
    ground = np.where(a.ids == 1)
    terrain = a.points(*ground)
    hollow = np.hypot(terrain[:, 0]-2.8, terrain[:, 1]+1.6) < .55
    film = a.channel("wetness")[ground]
    require(hollow.sum() >= 100 and not film[hollow].any() and np.count_nonzero(film) >= 100,
            "missing terrain contact or wet hollow")
    changes = []
    for view in (a, b):
        # Use fixed world-space patches in both depth reconstructions.
        _, err = projection(view, view.field)
        require(err <= 3, "moved surface depth")
        p = view.points(y, x)
        patches = []
        for station in (-.68, 1.48):
            selected = (abs(p[:, 0]+.59) < .15) & (abs(p[:, 1]-station) < .30)
            require(selected.sum() >= 100, "hidden impact")
            patches.append(float(np.median(p[selected, 2])))
        changes.append(patches)
    rise = [changes[0][0]-changes[1][0], changes[1][1]-changes[0][1]]
    require(min(rise) > .05, "backwater failed to follow rock")
    return dict(rise_m=rise, shield_pixels=int(hollow.sum()), wet_terrain_pixels=int(np.count_nonzero(film)))


def check(root, *, particles=False):
    meta = json.loads((root/"report.json").read_text())
    N = 238 if particles else 80
    DX, X, Y = lattice(N)
    require(meta["side"] == N and abs(meta["spacing_m"]-DX) < 1e-8, "wrong surface scale")
    physics = meta["physics"]
    require(meta["validation"] and not any(meta[k] for k in ("errors", "warnings", "sync")), "validation")
    require(physics["ticks"] == 600 and physics["negative"] == 0 and physics["cfl"] <= (.82001 if particles else .24000001)
            and physics["relative_error"] <= 1e-6, "closed basin")
    history = np.memmap(root/"history.f32", "<f4", "r", shape=(601, N, N, 4))
    shield = np.hypot(X-2.8, Y+1.6) < .55
    require(not history[:, shield, 3].any(), "shielded basin wet")
    shots = [Shot(root/name) for name in ("before", "crest", "exposed", "dry", "late")]
    before, crest, after, dry, late = shots
    require([s.tick for s in shots] == [0, 70, 210, 210, 390] and meta["half_life_ticks"] == 60
            and all(s.pose == before.pose and s.revision == before.revision
                    and np.array_equal(s.field, history[s.tick]) for s in shots)
            and not dry.wet and after.wet and late.wet, "mismatched controls")
    pixels, p95 = projection(crest, crest.field)
    _, stale = projection(crest, before.field)
    require(p95 <= 3 < stale, "projection or frozen surface control")
    y, x = np.where(before.ids == 6)
    points = before.points(y, x)
    summit = points[:, 2] > .85
    crown = (history[0, :, :, 0] > .85) & (np.hypot(X-.18, Y+.66) < .6)
    require(crown.sum() > 5 and not history[:, crown, 3].any(), "physical summit contact")
    high = y[summit], x[summit]
    coverage = np.fromfile(root/"ever-covered-or-wet.u8", "u1").reshape(H, W)
    require(not coverage[high].any() and meta["frames"] == (650 if particles else 613), "summit hit during sweep")
    require(summit.sum() >= 100 and all((s.ids[high] == 6).all() and not s.channel("wetness")[high].any()
                                        for s in shots), "covered or wet summit")
    shoulder = (points[:, 2] > .05) & (points[:, 2] < .28) & (points[:, 1] > -.15)
    change = shoulder & (crest.ids[y, x] == 2) & (after.ids[y, x] == 6)
    require(change.sum() >= 100 and coverage[y[change], x[change]].all(), "no rock-water-rock transition")
    # Keep only continuously emerged triangles. Reject renewed contact at
    # any of their three corners throughout the three half-lives.
    i, j = ((points[:, :2]/DX+(N-1)/2).T)
    dx, dy = i % 1, j % 1
    i, j = i.astype(int), j.astype(int)
    contact = history[after.tick:late.tick+1, :, :, 1].max(axis=0) >= .003
    emerged = ~(contact[j, i] | contact[j+1, i+1] | contact[j+(dy>dx), i+(dx>=dy)])
    same = change & emerged & (late.ids[y, x] == 6) & (dry.ids[y, x] == 6)
    sel = y[same], x[same]
    require(same.sum() >= 100 and all(np.array_equal(before.depth[sel], s.depth[sel])
                                     for s in (after, dry, late)), "material mismatch")
    delta = dry.channel("roughness")[sel] - after.channel("roughness")[sel]
    rest = dry.channel("roughness")[sel] - late.channel("roughness")[sel]
    wet = after.channel("wetness")[sel]
    decay = late.channel("wetness")[sel]
    rough = float(np.median(delta))
    residual = float(np.median(rest)/rough)
    film = float(np.median(decay)/np.median(wet))
    require(rough >= .08 and 0 <= residual <= .15 and 0 <= film <= .15, "missing or persistent gloss")
    lowered = Shot(root/"lowered")
    require(lowered.pose == dry.pose and np.array_equal(lowered.field[:,:,3], after.field[:,:,3])
            and np.array_equal(lowered.channel("roughness")[sel], dry.channel("roughness")[sel])
            and meta["stale_revision"] == "INVALID_OVERWASH", "height or revision control")
    require(not dry.channel("wetness")[sel].any(), "wet negative control")
    xray(after.path, png(after.path/"rgb.png"), after.depth, None).save(root/"xray_sheet.png")
    scores = np.zeros((H, W))
    scores[sel] = delta
    # Show a patch entirely inside the very same released material on
    # every row. Do not rank isolated pixels next to the moving shoreline.
    stable = np.zeros((H, W), dtype=np.int32)
    stable[sel] = 1
    total = np.pad(stable.cumsum(0).cumsum(1), ((1, 0), (1, 0)))
    count = total[96:, 144:] - total[:-96, 144:] - total[96:, :-144] + total[:-96, :-144]
    interior = np.zeros_like(stable, dtype=bool)
    interior[48:H-47, 72:W-71] = count == 96*144
    scores[~interior] = 0
    require(scores.max() >= .08, "no stable loupe patch")
    cells = []
    for name, s in (("Dry", dry), ("Exposed", after), ("Three half-lives", late)):
        for channel in ("rgb", "roughness"):
            crop, box = crop_edge(png(s.path/(channel+".png")), scores)
            cells.append((name+" / "+channel, crop, str(box[:2])))
    sheet("Loupe   /   400%", "Same exposed rock, 144 x 96 source pixels", cells, 2,
          (576, 384)).save(root/"loupe_sheet.png")
    return dict(physics=physics, water_pixels=pixels, p95_mm=p95, stale_p95_mm=stale,
                rock_water_rock=int(change.sum()), summit_pixels=int(summit.sum()), summit_changes=0,
                points=int(same.sum()), roughness_drop=rough, residual=residual, film_ratio=film,
                shield_cells=int(shield.sum()), shield_wet=0, edit=displaced(root))


def timings(root, proof, *, samples_per_pixel=4):
    data = json.loads((root/"report.json").read_text())
    require(data["binary"] == proof["binary"] and data["device"] == proof["device"]
            and data["frames"] == 2100 and data["budget_checks"] >= 2100
            and data["mode"] == "benchmark" and data["samples"] == samples_per_pixel
            and not data["validation"] and not any(data[k] for k in ("errors", "warnings", "sync"))
            and (data["width"], data["height"]) == (W, H),
            "mismatched or incomplete run")
    samples = np.asarray(data["timings_ms"])
    require(samples.shape == (1800, 8) and np.isfinite(samples).all() and samples.min() > 0,
            "missing intervals")
    wall, gpu, upload, snapshot, surface, prepare, sim, opaque = samples.T

    def p95(values):
        return float(np.sort(values)[1709])

    water = upload + snapshot + surface
    return dict(fps=data["fps"], gpu_ms=p95(gpu), water_ms=p95(water),
                water_over_1ms=int(np.count_nonzero(water > 1)),
                upload_ms=p95(upload), snapshot_ms=p95(snapshot), surface_ms=p95(surface),
                opaque_ms=p95(opaque), prepare_ms=p95(prepare), simulation_ms=p95(sim),
                frame_p99_ms=float(np.sort(wall)[1781]), over_33ms=int(np.count_nonzero(wall > 33.33)),
                peak_bytes=data["peak_bytes"])


def budget_failures(row):
    limits = dict(gpu_ms=8, water_ms=1, opaque_ms=1.8, frame_p99_ms=16.67, over_33ms=1,
                  simulation_ms=3, prepare_ms=3, peak_bytes=4*1024**3)
    failed = [f"{key} {row[key]} > {limit}" for key, limit in limits.items() if row[key] > limit]
    if not 100 <= row["fps"] < float("inf"):
        failed.append(f"invalid or low FPS {row['fps']}")
    return failed


if __name__ == "__main__":
    path = Path(sys.argv[1])
    result = check(path)
    if len(sys.argv) > 2:
        reference = json.loads((path/"report.json").read_text())
        result["timings"] = [timings(Path(folder), reference) for folder in sys.argv[2:]]
        result["budget_failures"] = {folder: failed for folder, row in zip(sys.argv[2:], result["timings"])
                                     if (failed := budget_failures(row))}
    # Preserve the measurements, including every failing series, for diagnosis.
    print(json.dumps(result, indent=2))
    if result.get("budget_failures"):
        print("1080p budget exceeded", file=sys.stderr)
        sys.exit(3)
