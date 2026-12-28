#!/usr/bin/env python3
"""Independent scene-space and screen-space checks for rendercheck wading."""

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from editor_window import check
from water_pixels import BENT, REJECTED, PLANAR, read


def plane(folder, name="id", fmt="u32"):
    dtype = "<f4" if fmt == "f32" else "<u4"
    return np.fromfile(folder/"view-0"/f"{name}.{fmt}.bin", dtype).reshape(540, 960)


def rgb(folder):
    return np.asarray(Image.open(folder/"view-0/rgb.png"), dtype=np.int16)[:, :, :3]


def elevation(folder):
    rows, cols, x, y, dx, datum = read(folder)["grid"]
    z = np.fromfile(folder/"height.f64", "<f8").reshape(rows, cols)
    return z+datum, x, y, dx


def ring_contrast(root, radii):
    # Project an annulus around each outer semicircle. Compare to the same
    # camera and tick with no field. Neither image contains airborne spray.
    folder = root/"wave-only"
    result = []
    for index in (1, 2):
        view = read(folder)["views"][index]["camera_pose"]
        eye = np.array(view["eye_m"])
        f = np.array(view["target_m"])-eye
        f /= np.linalg.norm(f)
        right = np.cross(f, [0, 0, 1])
        right /= np.linalg.norm(right)
        up = np.cross(right, f)
        scale = 270/np.tan(np.deg2rad(view["vertical_fov_deg"]*.5))
        path = f"view-{index}/rgb.png"
        a, b = [np.asarray(Image.open(p/path), dtype=np.int16) for p in (folder, root/"flat")]
        diff = abs(a-b)[:, :, :3].mean(axis=2)
        angle = np.linspace(-np.pi/2, np.pi/2, 96)[:, None]
        for x, radius in zip((-.4, .4), radii, strict=True):
            r = radius+np.linspace(-.14, .14, 31)
            points = np.stack((x+np.sign(x)*r*np.cos(angle), r*np.sin(angle),
                               np.zeros((len(angle), len(r)))), axis=-1)-eye
            factor = scale/(points@f)
            u = (480+factor*(points@right)).astype(int)
            v = (270-factor*(points@up)).astype(int)
            contrast = np.percentile(diff[v, u], 90, axis=1)
            result.append(float(np.median(contrast)))
            check(result[-1] >= 12, f"Weak ring in view {index} at {x} m")
    return result


def reflected_ball(folder):
    # This fixture has a released plank on the left and a striped sphere
    # on the right. Bound the orange reflection by the sphere silhouette.
    ids = plane(folder)
    red, _, blue = rgb(folder).transpose(2, 0, 1)
    right = np.arange(ids.shape[1]) > ids.shape[1]*.625
    ball = np.where(right & ((ids & 0xc0000000) == 0xc0000000))[1]
    reflection = np.where(right & (ids == 2) & (red-blue > 32))[1]
    check(len(ball) > 1000 and len(reflection) > 50, "Missing sphere or reflection")
    excess = int(max(0, ball.min()-reflection.min(), reflection.max()-ball.max()))
    check(excess <= 2, f"Reflection beyond the hull by {excess} px")
    return excess


def mirror(root):
    flat, waves, sky = (root/name for name in ("flat", "wave-only", "sky"))
    a, b, off = [(plane(f, "water-optics") & PLANAR) != 0 for f in (flat, waves, sky)]
    check(not off.any() and a.sum() > 20000, "Missing planar mirror control")
    check(np.abs(rgb(flat)-rgb(sky))[a].mean() > 5, "Planar bit without reflected RGB")

    def edge(mask):
        stem = mask[280:306, 450:515]
        check(stem.any(1).all(), "Lost stem")
        return 514-np.argmax(stem[:, ::-1], axis=1)

    bend = np.abs(edge(a)-edge(b))
    still = np.s_[260:320, 640:840]
    check(a[still].sum() > 200 and np.array_equal(a[still], b[still]), "Moving distant bank")
    check(3 <= bend.max() <= 15 and (bend >= 3).sum() >= 10, "Weak or excessive curvature")
    h, x, y, dx = elevation(waves)
    j, i = np.indices(h.shape)
    xx, yy = x+(i+.5)*dx, y+(j+.5)*dx
    fronts = []
    # Sample the outer semicircles to avoid interference from the other impact.
    for center, tick in ((-.4, 12), (.4, 30)):
        radius = np.hypot(xx-center, yy)
        expected = np.sqrt(.28*9.80665)*(read(waves)["motion_tick"]-tick+1)/60
        region = (center*(xx-center) > 0) & (np.abs(radius-expected) < .16)
        trough = region & (h < -.001)
        crest = region & (h > .0005)
        check(trough.sum() > 10 and crest.sum() > 10, "Missing ring")
        fronts.append(float(np.median(radius[trough])))
    check(fronts[0]-fronts[1] > .3, "Indistinguishable wavefronts")
    return dict(bend_px=int(bend.max()), stable_edge_px=0, radii_m=fronts,
                ring_contrast_rgb8=ring_contrast(root, fronts),
                reflected=int(a.sum()), stable_pixels=int(a[still].sum()))


def camera(folder):
    view = read(folder)["views"][0]["camera_pose"]
    eye = np.array(view["eye_m"])
    forward = np.array(view["target_m"])-eye
    forward /= np.linalg.norm(forward)
    scale = np.tan(np.deg2rad(view["vertical_fov_deg"]*.5))/270
    return eye, forward[1], forward[2], scale


def refraction(folder):
    op = plane(folder, "water-optics")
    used, refused = (op & BENT) != 0, (op & REJECTED) != 0
    check(not (used & refused).any(), "Rejected sample used")
    eye, c, s, scale = camera(folder)
    depth = plane(folder, "opaque-depth", "f32")
    h, left, bottom, dx = elevation(folder)
    y, x = np.where(used | refused)
    u = x+((op[y, x] >> 16) & 31)-15
    v = y+((op[y, x] >> 21) & 31)-15
    valid = (u >= 0) & (v >= 0) & (u < 959) & (v < 539)
    for i, j in ((0, 0), (1, 0), (0, 1), (1, 1)):
        a, b = (u+i).clip(0, 959), (v+j).clip(0, 539)
        z = depth[b, a]
        r = (270-b)*scale
        px = eye[0]+(a+.5-480)*scale*z
        py = eye[1]+(c-s*r)*z
        pz = eye[2]+(s+c*r)*z
        gx, gy = (px-left)/dx-.5, (py-bottom)/dx-.5
        col = np.floor(gx).astype(int).clip(0, h.shape[1]-2)
        row = np.floor(gy).astype(int).clip(0, h.shape[0]-2)
        f, g = (gx-col).clip(0, 1), (gy-row).clip(0, 1)
        level = ((1-g)*((1-f)*h[row, col]+f*h[row, col+1]) +
                 g*((1-f)*h[row+1, col]+f*h[row+1, col+1]))
        valid &= (z > 0) & (pz < level-.0019)
    leaks = int((used[y, x] & ~valid).sum())
    check(not leaks and used.sum() >= 100 and refused.sum() >= 20, f"{folder}: {leaks} leaks")
    return dict(accepted=int(used.sum()), rejected=int(refused.sum()), leaks=leaks)


def flight(root, first, last):
    before, after = [root/f"flight-{t}" for t in (first, last)]
    eye, c, s, scale = camera(after)
    launch = np.array(read(before)["drops"])
    dt = (last-first)/60
    xyz = launch[:, :3]+launch[:, 3:6]*dt
    xyz[:, 2] -= .5*9.80665*dt*dt
    x, y, z = (xyz-eye).T
    depth = y*c+z*s
    px, py = 480+x/(scale*depth), 270-(z*c-y*s)/(scale*depth)
    mask = plane(after) == 8
    sy, sx = np.where(mask)
    d = plane(after, "depth", "f32")[mask]
    opaque = plane(after, "opaque-depth", "f32")[mask]
    check((d > 0).all() and ((opaque == 0) | (d < opaque)).all(), "Spray behind solid depth")
    # Match pixels by depth as well as position. A closer overlapping drop
    # or a solid may hide a predicted centre, but may never count as a match.
    errors = []
    for u, v, w in zip(px, py, depth):
        visible = np.abs(d-w) < .001
        if visible.any():
            errors.append(float(np.hypot(sx[visible]+.5-u, sy[visible]+.5-v).min()))
    check(len(errors) >= 5 and max(errors) <= 2, f"{after}: ballistic residuals {errors}")
    return dict(visible=len(errors), predicted=len(launch), max_error_px=max(errors), pixels=len(d))


def sharpness(movie, control):
    reports = [read(f) for f in (movie, control)]
    check(reports[0]["sequence_taa_frames"] == 479 and reports[0]["sequence_resets"] == 1
          and reports[1]["sequence_taa_frames"] == 0, "Discontinuous TAA")
    check(reports[0]["samples"] == reports[1]["samples"] == 4, "Expected matched gameplay MSAA")
    path = np.array(reports[0]["trajectory"])
    check(np.array_equal(path[:, :4], np.array(reports[1]["trajectory"])[:, :4])
          and np.array_equal(path[:, 0], np.arange(480)) and np.all(path[120:360, 1] == 0)
          and np.all(np.diff(path[:121, 1]) > 0) and np.all(np.diff(path[359:, 1]) > 0)
          and path[240, 2]-path[60, 2] > .5, "Invalid pan/hold/pan or stationary plank")
    frames = [np.memmap(f/"frames.rgba", "u1", "r").reshape(480, 720, 1280, 4)
              for f in (movie, control)]
    masks = [np.memmap(f/"mask.u8", "u1", "r").reshape(240, 720, 1280)
             for f in (movie, control)]
    # The upper branches stay clear of all moving objects. Test the full
    # Halton cycle well inside the hold, after the pan history has settled.
    branches = frames[0][156:172, :184, :, :3]
    check(np.max(np.ptp(branches[0], axis=1)) > 60, "Missing high-contrast silhouette")
    jump = int(np.ptp(branches, axis=0).max())
    check(jump <= 3, f"Static silhouette flicker {jump} RGB8")
    ratios, counts = [], []
    for t in range(120, 360):
        # Use the same interior water pixels for both images. Require visible
        # motion in the unjittered reference independently of the reactive bit.
        common = (masks[0][t-120] == 2) & (masks[1][t-120] == 2)
        interior = common[:-1, :-1] & common[1:, :-1] & common[:-1, 1:]
        y, x = np.nonzero(interior[::2, ::2])
        y, x = y*2, x*2
        moved = np.max(np.abs(frames[1][t, y, x, :3].astype(int) -
                              frames[1][t-1, y, x, :3]), axis=1) >= 3
        y, x = y[moved], x[moved]
        counts.append(len(y))
        check(len(y) >= 100, "No moving water")

        def detail(image):
            center = image[y, x, :3].astype(np.int16)
            return np.abs(center-image[y+1, x, :3]).mean()+np.abs(center-image[y, x+1, :3]).mean()

        ratios.append(float(detail(frames[0][t])/detail(frames[1][t])))
    ratio = float(np.median(ratios))
    check(.85 <= ratio < 2, f"Water sharpness {ratio}")
    return dict(median_ratio=ratio, static_peak_rgb8=jump, frames=len(ratios), min_pixels=min(counts),
                plank_3s_m=float(path[240, 2]-path[60, 2]), ratios=ratios)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("proof", type=Path)
    parser.add_argument("movie", type=Path)
    parser.add_argument("reference", type=Path)
    args = parser.parse_args()
    root = args.proof
    proof = read(root)
    check(proof["validation"] and not any(proof[k] for k in ("errors", "warnings", "sync"))
          and proof["binary"] == read(args.movie)["binary"] == read(args.reference)["binary"],
          "Invalid validation or mixed executables")
    for negative in ("no-spray", "slow", "dry-boots"):
        check(not (plane(root/negative) == 8).any(), "Unexpected drops")
    check(not read(root/"slow")["drops"] and (plane(root/"boots-65") == 8).sum() > 20,
          "Missing fast/slow separation")
    data = dict(mirror=mirror(root), slow_drops=0,
                refraction={f: refraction(root/f) for f in ("boots-65", "boots-75", "flight-110", "flight-120")},
                reflection_excess_px=[reflected_ball(root/f"flight-{t}") for t in (110, 120)],
                spray=flight(root, 17, 24), ball=flight(root, 110, 120),
                taa=sharpness(args.movie, args.reference))
    print(json.dumps(data, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
