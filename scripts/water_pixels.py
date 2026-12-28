"""Reproject opaque D32 samples and audit the water shader against independent captures."""

from pathlib import Path
import json
import math

import numpy as np

from editor_window import check, decoded, sha
from pbr_checks import hdr

EXAMPLE = Path("examples/water")
SCENE = EXAMPLE/"scene.json"
LOAD = ("--ball-mass-kg", 620, "--timber-kg-m3", 1100)
LAKE = ("--grass", "--no-crossings")
SUNK = (*LAKE, *LOAD)
LEVEL = -.96
PLANAR = 1 << 31
LIT = 1 << 28
BENT = 1 << 27
REJECTED = 1 << 26


def read(folder):
    return json.loads((folder/"report.json").read_text())


def plane(folder, name, shape):
    floating = name.endswith("depth")
    suffix, dtype = (".f32.bin", "<f4") if floating else (".u32.bin", "<u4")
    raw = np.fromfile(folder/(name+suffix), dtype=dtype)
    check(raw.size == math.prod(shape) and np.isfinite(raw).all(), f"Invalid {folder}/{name}")
    return raw.reshape(shape)


def rays(camera, shape):
    """Vertical ray components at pixel centers, upper edges and unit viewing cosines."""
    h, w = shape
    eye = np.array(camera["eye_m"], dtype=float)
    forward = np.array(camera["target_m"])-eye
    forward /= np.linalg.norm(forward)
    scale = math.tan(math.radians(camera["vertical_fov_deg"]/2))*2/h
    vx = (np.arange(w)+.5-w/2)*scale
    vy = (h/2-np.arange(h)-.5)[:, None]*scale
    up = np.linalg.norm(forward[:2])
    z = forward[2] + vy*up
    return z, z+.5*scale*up, -z/np.sqrt(1+vx*vx+vy*vy)


class View:
    def __init__(self, folder, camera=None):
        self.folder = folder
        self.rgb = decoded(folder/("scene.png" if camera else "rgb.png"))
        shape = self.rgb.shape[:2]
        self.ids = plane(folder, "id", shape)
        self.water = self.ids == 2
        self.opaque = plane(folder, "opaque-id", shape)
        self.op = plane(folder, "water-optics", shape)
        check(np.array_equal(self.op & 255, self.water * 2) and self.water.sum() > 10000,
              f"Missing or stray optical samples at {folder}")
        check(not (self.opaque == 2).any(), "Snapshot already contains water")
        self.F = ((self.op >> 8) & 255)/255
        if camera is None:
            camera = read(folder.parent)["views"][int(folder.name[-1])]["camera_pose"]
        center, high, self.cosine = rays(camera, shape)
        depth = plane(folder, "opaque-depth", shape)
        self.column = LEVEL - camera["eye_m"][2] - center*depth
        self.upper = camera["eye_m"][2] + high*depth

    def flag(self, bit):
        return (self.op & bit) != 0

    def match(self, folder):
        for name in ("id.u32.bin", "depth.f32.bin", "opaque-id.u32.bin", "opaque-depth.f32.bin"):
            check(sha(self.folder/name) == sha(folder/name), f"Geometry changed in {folder}: {name}")


def footprint(op, upper, opaque):
    """Check all four actual filter taps. Decode rejected candidates separately."""
    h, w = op.shape
    bent, rejected = (op & BENT) != 0, (op & REJECTED) != 0
    check(not (bent & rejected).any(), "Rejected refraction was sampled")
    y, x = np.nonzero(bent | rejected)
    u = x + ((op[y, x] >> 16) & 31).astype(int) - 15
    v = y + ((op[y, x] >> 21) & 31).astype(int) - 15
    inside = (u >= 0) & (v >= 0) & (u+1 < w) & (v+1 < h)
    used = bent[y, x]
    check(not (used & ~inside).any(), "Sampled outside the opaque image")
    u, v, used = u[inside], v[inside], used[inside]
    peak = np.full(len(v), -np.inf)
    refused = []
    for dx, dy in ((0, 0), (1, 0), (0, 1), (1, 1)):
        z = upper[v+dy, u+dx]
        peak = np.maximum(peak, z)
        bad = ~used & (z >= LEVEL)
        refused.append(opaque[v[bad]+dy, u[bad]+dx])
    # Allow 0.1 mm for the float inverse projection against the double oracle.
    leaks = int(np.count_nonzero(~(peak[used] < LEVEL-.0019)))
    check(leaks == 0, "Above-water sample in refracted footprint")
    check(np.all(peak[~used] >= LEVEL-.0021), "Valid water footprint rejected")
    return dict(accepted=int(bent.sum()), rejected=int(rejected.sum()), outside=int((~inside).sum()),
                tested_taps=int(bent.sum())*4, foreground_leaks=leaks), np.concatenate(refused)


def guard(view, reference, report):
    view.match(reference)
    result, refused = footprint(view.op, view.upper, view.opaque)
    check(result["accepted"] > 10000 and len(refused) > 500, "Inactive foreground challenge")
    plank_ids = [p["id"] for p in report["bridges"][0]["planks"]]
    result.update(ball=int((refused == report["ball_id"]).sum()),
                  grass=int((refused == report["grass_id"]).sum()),
                  planks=int(np.isin(refused, plank_ids).sum()))
    check(min(result["ball"], result["planks"], result["grass"]) > 50,
          "The rejected taps must actually hit the ball, planks and grass")
    other = decoded(reference/"rgb.png")
    ids = view.ids
    front = np.isin(ids, [report["ball_id"], *plank_ids, report["grass_id"]])
    # Exclude partially covered silhouette pixels where MSAA also resolves water.
    core = front.copy()
    for axis in (0, 1):
        for step in (1, -1):
            core &= np.roll(front, step, axis=axis)
    unchanged = core | view.flag(REJECTED)
    check(core.sum() > 4000 and np.array_equal(other[unchanged], view.rgb[unchanged]),
          "Refraction modified the foreground or the unshifted fallback")
    result["foreground_core"] = int(core.sum())
    return result


def submerged(board, ball):
    deck = next(c for c in json.loads(SCENE.read_text())["commands"] if c["id"] == "planks")
    span = math.dist(deck["position_mm"][:2], deck["end_mm"][:2])/1000 - 2*1.50
    x, y, z, w = board["rotation_xyzw"]
    half_z = span*abs(x*z-y*w) + .44*abs(y*z+x*w) + .08*abs(.5-x*x-y*y)
    depths = dict(ball=LEVEL-ball[2]-.5, plank=LEVEL-board["position_m"][2]-half_z)
    check(depths["ball"] > .4 and depths["plank"] > .2, "A body still intersects the surface")
    return depths


def extinction(color, clear, path, interior):
    """Estimate inverse metres from shadowed bed contrast before tone mapping."""
    # Over three neighbouring pixels at nearly equal depth, the reflected
    # and in-scattered terms vary slowly. The second difference cancels
    # local linear offsets and isolates the attenuated high-frequency bed.
    use = interior[:, 1:-1] & interior[:, :-2] & interior[:, 2:]
    use &= np.abs(path[:, 2:]-path[:, :-2]) < .025

    def contrast(image):
        return 2*image[:, 1:-1] - image[:, :-2] - image[:, 2:]

    a, b = contrast(color), contrast(clear)
    estimates = []
    for channel, expected in enumerate((.93, .442, .316)):
        mask = use & (np.abs(b[:, :, channel]) > .0006)
        check(mask.sum() > 5000, "Insufficient shadowed bed contrast")
        observed = a[:, :, channel][mask]/b[:, :, channel][mask]
        sigma = -np.log(np.maximum(.001, observed))/path[:, 1:-1][mask]
        low, median, high = map(float, np.quantile(sigma, [.25, .5, .75]))
        check(abs(median-expected) < .035 and high-low < .15, "Incorrect optical extinction")
        estimates.append(dict(count=int(mask.sum()), median=median, q25=low, q75=high))
    return estimates


def transmission(view, dry, clear, straight, report):
    view.match(clear)
    view.match(straight)
    shape = view.ids.shape
    check(np.array_equal(view.opaque, plane(dry, "id", shape)), "Wrong opaque objects")
    check((plane(dry, "depth", shape)[view.water] >=
           plane(view.folder, "depth", shape)[view.water]).all(), "Foreground lost to water")
    check(not (plane(straight, "water-optics", shape) & (BENT | REJECTED)).any(),
          "Unshifted control still refracts")
    color, direct = hdr(view.folder)[:, :, :3], hdr(clear)[:, :, :3]
    bed = decoded(dry/"rgb.png").astype(float)
    ref = decoded(straight/"rgb.png").astype(float)
    plank = report["bridges"][0]["planks"][0]
    check(plank["fracture_tick"] == 147 and report["fractures"] == 1, "Missing physical fracture")
    opaque = view.opaque != 0
    z0 = plane(dry, "depth", shape)[opaque]
    nearest = plane(view.folder, "opaque-depth", shape)[opaque]
    closer = int((nearest < z0-.001).sum())
    check((nearest > 0).all() and (nearest <= z0).all() and closer > 10000,
          "Opaque MSAA guard did not use minimum depth")
    results = {"top_depth_m": submerged(plank, report["ball_position_m"]),
               "nearer_than_sample_zero": closer}
    ground = view.opaque == 1
    shadow = (decoded(view.folder/"shadow.png")[:, :, 0] == 0) & (decoded(dry/"shadow.png")[:, :, 0] == 0)
    interior = view.water & ground & shadow & (view.column > .25) & (view.cosine > .65) & (view.F < .05)
    # Approximate the path with the straight ray only in the steep, smooth-depth region.
    path = view.column / np.maximum(.01, view.cosine)
    results["extinction_per_m_rgb"] = extinction(color, direct, path, interior)
    for name, mask, minimum in (
            ("shallow", ground & (view.column >= .05) & (view.column <= .45), 50000),
            ("deep", ground & (view.column > 1.3), 50000),
            ("ball", view.opaque == report["ball_id"], 8000),
            ("plank", view.opaque == plank["id"], 15000)):
        mask &= view.water
        a, b = view.rgb[mask].mean(1), bed[mask].mean(1)
        check(len(a) > minimum and min(a.std(), b.std()) > 4, f"Insufficient contrast on {name}")
        correlation = float(np.corrcoef(a, b)[0, 1])
        ratio = color[mask].mean(0)/direct[mask].mean(0)
        bend = float(np.abs(view.rgb[mask]-ref[mask]).mean())
        check(correlation > .68 and .05 < bend < 18 and 0 < ratio[0] < ratio[1] < ratio[2],
              f"Unrecognizable, unbent or spectrally invalid {name}")
        results[name] = dict(pixels=len(a), luma_correlation=correlation, bend_mae=bend,
                             hdr_ratio_rgb=ratio.tolist(), mean_rgb8=float(a.mean()))
    check(results["deep"]["mean_rgb8"] < .7*results["shallow"]["mean_rgb8"] and
          results["deep"]["hdr_ratio_rgb"][0] < .6*results["shallow"]["hdr_ratio_rgb"][0],
          "No depth gradient in radiance")
    return results


def angles(steep, grazing, no_reflections):
    metrics = {}
    for key, view in (("steep", steep), ("grazing", grazing)):
        mask = view.water & (view.column > .35)
        # With no wind the geometric normal is exact. The shore fade can
        # only reduce F, so measure the unfaded interior of each footprint.
        expected = .02037 + .97963*(1-view.cosine.clip(0, 1))**5
        error = np.abs(view.F-expected)[mask]
        f = float(np.median(view.F[mask]))
        check(len(error) > 50000 and np.quantile(error, .90) < .0021,
              f"Schlick mismatch in {key}")
        metrics[key] = dict(median_f=f, p90_abs_error=float(np.quantile(error, .9)),
                            pixels=len(error), planar=int(view.flag(PLANAR).sum()))
    grazing.match(no_reflections)
    variance = np.abs(decoded(no_reflections/"rgb.png").astype(float)-grazing.rgb)
    sky = plane(no_reflections, "water-optics", grazing.ids.shape)
    check(not (sky & PLANAR).any() and variance[grazing.water].mean() > 5 and
          .019 <= metrics["steep"]["median_f"] < .03 and metrics["grazing"]["median_f"] > .25
          and metrics["grazing"]["planar"] > 50000, "Fresnel or reflected landscape missing")
    border = np.zeros_like(grazing.water)
    border[:, :20] = border[:, -20:] = border[-20:, :] = True
    missed = grazing.water & border & ~grazing.flag(PLANAR)
    fallback = grazing.rgb[missed].mean(1)
    check(len(fallback) > 2000 and fallback.min() > 25 and
          decoded(no_reflections/"rgb.png")[grazing.water & border].mean(1).min() > 10,
          "Dark edge where reflected geometry misses")
    metrics["edge_sky_samples"] = len(fallback)
    metrics["minimum_edge_sky"] = float(fallback.min())
    metrics["planar_mae"] = float(variance[grazing.water].mean())
    return metrics


def shore(view, dry, no_mirror):
    view.match(no_mirror)
    height, width = view.water.shape
    x = np.arange(35, width*41//100)
    y = np.argmax(view.water[:, x], axis=0)
    check((y > 40).all() and (y < height-50).all() and
          (view.ids[y-1, x] == 1).all(), "Expected an unobstructed rear shore")
    light = decoded(view.folder/"shadow.png")[y, x, 0]
    check(np.mean(light < 32) > .85, "Bank moved into direct sun")
    intensity = view.rgb.mean(axis=2)
    reference = decoded(dry/"rgb.png").mean(axis=2)
    fallback = decoded(no_mirror/"rgb.png").mean(axis=2)
    jump = np.abs(intensity[y, x] - intensity[y-1, x])
    loss = reference[y, x] - intensity[y, x]
    edge = np.abs(intensity[y, x] - fallback[y, x])
    water = intensity[y[None, :] + np.arange(20)[:, None], x]
    check(np.quantile(jump, .95) < 14 and np.quantile(loss, .99) < 7 and
          np.quantile(edge, .95) < 4 and water.min() > 5,
          "Dark reflection seam or discontinuity at the shaded contact")
    return dict(columns=len(x), p95_contact_step=float(np.quantile(jump, .95)),
                p99_darkening=float(np.quantile(loss, .99)),
                p95_reflection_delta=float(np.quantile(edge, .95)), minimum=float(water.min()))


def waves(first, second, calm, still, no_specular):
    """The cove faces the sun and excludes the moving ball, deck and their shadows."""
    first.match(no_specular)
    shared = first.water & second.water & calm.water & still.water
    normals = [decoded(v.folder/"normal.png")[shared] for v in (first, second, calm, still)]
    dynamic = int((normals[0] != normals[1]).any(axis=1).sum())
    shifted = int(((first.flag(PLANAR) ^ second.flag(PLANAR)) & shared).sum())
    calm_normal = int((normals[2] != normals[3]).any(axis=1).sum())
    calm_color = int((calm.rgb[shared] != still.rgb[shared]).any(axis=1).sum())
    check(shared.sum() > 200000 and dynamic > .9*shared.sum() and shifted > 1000 and
          calm_normal == calm_color == 0
          and not (calm.op & (BENT | LIT)).any(), "Frozen waves or a moving calm surface")
    highlights = [(hdr(path)[:, :, :3].mean(2)[shared] > 2) for path in
                  (first.folder, second.folder, calm.folder, still.folder, no_specular)]
    changes = int((highlights[0] != highlights[1]).sum())
    check(changes > 4000 and highlights[0].sum() > 5000 and not highlights[4].any() and
          np.array_equal(highlights[2], highlights[3]), "Missing or static solar highlights")
    return dict(water=int(shared.sum()), moving_normals=dynamic, changed_planar_coverage=shifted,
                glints=[int(g.sum()) for g in highlights], changing_glints=changes,
                calm_changed_rgb=calm_color, calm_changed_normals=calm_normal)


def caustics(first, second, dry, off, later_off, low, low_off, no_foam):
    first.match(off)
    second.match(later_off)
    first.match(no_foam)
    low.match(low_off)
    mask = first.water & second.water & (first.opaque == 1) & (second.opaque == 1)
    shadow = decoded(dry/"shadow.png")[:, :, 0]
    shallow = mask & (first.column > .13) & (first.column < .6)
    sun = shallow & (shadow > 245)
    shade = shallow & (shadow < 2)
    deep = mask & (shadow > 245) & (first.column > 1.3)
    check(min(sun.sum(), shade.sum(), deep.sum()) > 10000, "Missing optical depth or shadow samples")

    def isolate(view, disabled):
        check(not (plane(disabled, "water-optics", mask.shape) & LIT).any(), "Caustics still active")
        return (hdr(view.folder)-hdr(disabled))[:, :, :3]

    delta = isolate(first, off)
    motion = int((np.abs(delta-isolate(second, later_off))[sun].mean(1) > .01).sum())
    signal = np.abs(delta).mean(2)
    lit = first.flag(LIT)
    check(motion > 10000 and lit[sun].sum() > 5000 and lit[shade].mean() < .005 and
          signal[sun].mean() > .01 and signal[shade].mean() < .01 * signal[sun].mean() and
          signal[deep].mean() < .25 * signal[sun].mean() and
          np.abs(isolate(low, low_off)[mask]).mean() < .001,
          "Caustics ignore motion, sunlight, shadow or depth")
    foam = np.abs(decoded(no_foam/"rgb.png").astype(float)-first.rgb)
    trace = mask & (foam.max(2) > 0)
    check(trace.sum() > 2000 and first.column[trace].max() < .069 and foam[trace].mean() < 12,
          "Meniscus absent, too bright or outside the contact strip")
    return dict(sun_hdr_mae=float(signal[sun].mean()), shadow_hdr_mae=float(signal[shade].mean()),
                deep_hdr_mae=float(signal[deep].mean()), moving_caustics=motion,
                bright_sun=int(lit[sun].sum()), bright_shadow=int(lit[shade].sum()),
                contact_pixels=int(trace.sum()), contact_max_m=float(first.column[trace].max()),
                contact_rgb8_mae=float(foam[trace].mean()))


def rock_contact(view, disabled):
    view.match(disabled)
    changed = (view.rgb != decoded(disabled/"rgb.png")).any(2)
    stone = read(view.folder.parent)["object_ids"]["stone"]
    contact = changed & view.water & (view.opaque == stone)
    check(contact.sum() > 300 and view.column[contact].max() < .069,
          "No narrow contact on the partially immersed stone")
    return int(contact.sum())
