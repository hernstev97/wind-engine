#!/usr/bin/env python3
"""Measure WIND-28 from synchronized rendercheck planes. No GPU or display."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from verify_gpu import check, live_metrics, sha


def read(folder):
    return json.loads((folder/"report.json").read_text())


def plane(folder, name):
    return np.asarray(Image.open(folder/(name+".png")).convert("RGB"))


def scalar(folder, name):
    return plane(folder, name)[:, :, 0].astype(int)


def profile(folder, view):
    # Both 94 mm spheres project their shadow centres onto the same row
    # at 45 degrees. This strip crosses both flanks below the visible mesh.
    path = folder/f"view-{view}"
    shadow = scalar(path, "shadow")
    ids = np.fromfile(path/"id.u32.bin", "<u4").reshape(shadow.shape)
    check(shadow.shape == (540, 960) and np.all(ids[280:301] == 1), "Obstructed strip")
    rows = []
    for strip in np.hsplit(shadow[280:301], 2):
        check(np.all(strip.min(1) < 70) and np.all(strip.max(1) == 255), "No resolved shadow")
        rows.append(dict(mean=float(strip.mean()),
                         gradient=float(np.median(np.max(abs(np.diff(strip)), axis=1))),
                         width=float(np.median(((strip > 25) & (strip < 230)).sum(1))/2)))
    return rows


def penumbra(rows):
    near, far = rows
    return near["gradient"] > 1.5*far["gradient"] and far["width"] > 2*near["width"] > 0


def crossing(folder, indices, split):
    report = read(folder)
    heights = [report["views"][i]["camera_pose"]["eye_m"][2] for i in indices]
    # Even the outer flank at 0.36 m lateral offset crosses this radius.
    check(np.hypot(heights[0], .36) < split < heights[-1], "Did not cross split")
    samples = [profile(folder, i) for i in indices]
    delta = {key: max(float(np.ptp([row[side][key] for row in samples])) for side in range(2))
             for key in ("mean", "gradient", "width")}
    check(delta["mean"] < 2 and delta["gradient"] <= 4 and delta["width"] <= 3,
          f"Discontinuous split at {split} m: {delta}")
    return dict(radius_m=split, heights=heights, range=delta, profiles=samples)


def jitter(frame, base):
    # The shadow plane precedes temporal reconstruction. Match the renderer's
    # 16 moving phases, signed 1/256-pixel offsets and unjittered first frame.
    if not frame:
        return 0
    phase = (frame-1) % 16 + 1
    weight, value = 1, 0
    while phase:
        weight /= base
        value += weight*(phase % base)
        phase //= base
    return round((value-.5)*128)/256


def far_sweep(folder):
    report = read(folder)
    views = report["views"]
    check(report["taa"] and report["taa_resets"] == 1 and report["taa_frames"] == 180 and len(views) == 181 and
          report["shadow_cascades"] == 3 and report["pcss"], "Incomplete far sweep")
    # Track both shadow flanks on the same ground strips as the eye moves.
    u, v = np.meshgrid(np.r_[-390:-110:2, 110:390:2]*.001, np.arange(20, 62, 2)*.001)
    ground = np.stack([-.6*u+.8*v, .8*u+.6*v, np.zeros_like(u)], axis=2)
    samples, distances, lateral = [], [], []
    halo, asymmetry = [], []
    for i, view in enumerate(views):
        camera = view["camera_pose"]
        eye = np.asarray(camera["eye_m"])
        forward = camera["target_m"] - eye
        forward /= np.linalg.norm(forward)
        right = np.cross(forward, [0, 0, 1])
        right /= np.linalg.norm(right)
        relative = ground - eye
        distances.append(np.linalg.norm(relative, axis=2))
        lateral.append(eye @ right)
        scale = 270/np.tan(np.deg2rad(camera["vertical_fov_deg"]*.5))/(relative @ forward)
        x = 479.5 + jitter(i, 2) + (relative @ right)*scale
        y = 269.5 + jitter(i, 3) + (relative @ np.cross(forward, right))*scale
        check(x.min() >= 0 and x.max() < 959 and y.min() >= 0 and y.max() < 539, "Clipped sweep")
        path = folder/f"view-{i}"
        ids = np.fromfile(path/"id.u32.bin", "<u4").reshape(540, 960)
        shadow = np.asarray(Image.open(path/"shadow.png").convert("L"), dtype=float)
        values = np.zeros_like(x)
        for a in (x.astype(int), x.astype(int)+1):
            for b in (y.astype(int), y.astype(int)+1):
                check(np.all(ids[b, a] == 1), "Obstructed far receiver")
                values += shadow[b, a]*(1-abs(x-a))*(1-abs(y-b))
        check(all(side.min() < 70 and side.max() > 240 for side in np.hsplit(values, 2)),
              "Missing far shadow")
        # Mirror the elevated sphere's projected flanks about u = 250 mm.
        raised = values[:, u[0] >= .112]
        asymmetry.append(float(abs(raised-raised[:, ::-1]).mean()))
        # Ground directly above the grounded silhouette faces the sun.
        rows, cols = np.nonzero(ids == report["object_ids"]["touch"])
        check(rows.size > 0 and rows.min() >= 24, "Missing grounded sphere")
        band = np.s_[rows.min()-24:rows.min(), cols.min():cols.max()+1]
        check(np.all(ids[band] == 1), "Obstructed sunward ground")
        halo.append(int((shadow[band] < 245).sum()))
        samples.append(values)
    far = np.flatnonzero(np.min(distances, axis=(1, 2)) >= 13.5)
    check(distances[0].max() < 10.5 and distances[-1].min() > 14.6 and
          np.all(np.diff(distances, axis=0) > 0) and len(far) >= 48 and
          abs(lateral[-1]-lateral[far[0]]) > .2, "Did not traverse the far cascade")
    delta = abs(np.diff(samples, axis=0))
    means = delta.mean(axis=(1, 2))
    check(means.max() < 3 and delta.max() < 32 and
          len({v["hashes"]["shadow.png"] for v in views}) == len(views), "Far shadow jump or freeze")
    check(max(asymmetry) < 6 and max(halo) == 0,
          f"Distorted far shadow: asymmetry {max(asymmetry)}, halo pixels {max(halo)}")
    return dict(far_frames=len(far), peak=float(delta.max()), mean_steps=means.tolist(),
                max_asymmetry=max(asymmetry), halo_pixels=max(halo))


def overhead_sweep(folder):
    report = read(folder)
    views = report["views"]
    check(len(views) == 131 and report["taa_frames"] == 130 and report["pcss"] and
          report["shadow_cascades"] == 3, "Incomplete projection fade")
    # Perspective scales projected area by 1/z². Track the full pair of
    # shadows, including the instant the old near map becomes available.
    area = []
    for i, view in enumerate(views):
        camera = view["camera_pose"]
        height = camera["eye_m"][2]
        check(abs(height-(5.2+i*.02)) < .001 and camera["vertical_fov_deg"] == 12,
              "Wrong overhead path")
        shadow = scalar(folder/f"view-{i}", "shadow")
        area.append(float((255-shadow).sum()*height**2/255))
    peak = float(np.max(abs(np.diff(area))/area[:-1]))
    check(min(area) > 0 and peak < .01, f"Projection pop: {peak}")
    return dict(frames=len(views), peak_area_fraction=peak)


def distance_sweep(folder):
    report = read(folder)
    views = report["views"]
    check(len(views) == 121 and report["taa_frames"] == 120 and report["pcss"] and
          report["shadow_cascades"] == 3, "Incomplete gameplay sweep")
    feet = np.array([foot["point_m"] for foot in report["robot"]["feet"]])
    distances, edges = [], []
    for i, view in enumerate(views):
        camera = view["camera_pose"]
        distances.append(np.linalg.norm(feet-camera["eye_m"], axis=1))
        ids = np.fromfile(folder/f"view-{i}/id.u32.bin", "<u4")
        check(camera["vertical_fov_deg"] == 36 and view["grass"]["drawn"] > 0 and
              (ids == 7).sum() > 500 and (ids == report["object_ids"]["granite"]).sum() > 500,
              f"Missing robot, rock or grass at frame {i}")
        # Follow the half-visibility edge cast by the granite onto grass.
        # Average across five columns to avoid counting single grass blades.
        _, x = np.where(ids.reshape(540, 960) == report["object_ids"]["granite"])
        right, width = x.max()+1, x.max()-x.min()+1
        band = np.s_[270-width//8:270+width//16, right:right+width]
        check(np.all(np.isin(ids.reshape(540, 960)[band], [1, 5])), "Obstructed shadow edge")
        shadow = scalar(folder/f"view-{i}", "shadow")[band]
        profile = np.convolve(shadow.mean(0), np.ones(5)/5, mode="valid")
        check(profile[0] < 127.5 < profile[-1], "Missing granite shadow")
        j = np.flatnonzero(profile >= 127.5)[0]
        edges.append(right+j+1+(127.5-profile[j-1])/(profile[j]-profile[j-1]))
    peak = float(max(abs(np.diff(edges))))
    check(peak < 2 and edges[0]-edges[-1] > 30, f"Granite shadow jumped or stalled: {peak}")
    check(max(distances[0]) < 10.5 and min(distances[-1]) > 13.5 and
          np.all(np.diff(distances, axis=0) > 0), "Incomplete gameplay crossing")
    return dict(frames=len(views), start_m=distances[0].tolist(), end_m=distances[-1].tolist(),
                peak_edge_step_px=peak)


def slab(folder, contact, camera, sun):
    # Independently reproject the eight possible hits using the D32 readback.
    # No normal/ID test here. Even one valid depth is necessary for a hit.
    h, w = contact.shape
    depth = np.fromfile(folder/"depth.f32.bin", "<f4").reshape(h, w)
    y, x = np.where(contact < 255)
    z = depth[y, x]
    f = h*.5/np.tan(np.deg2rad(camera["vertical_fov_deg"]*.5))
    forward = np.subtract(camera["target_m"], camera["eye_m"])
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    a = np.deg2rad(sun)
    d = np.array([right, np.cross(forward, right), forward]) @ [-.8*np.cos(a), -.6*np.cos(a), np.sin(a)]
    px = z/f
    thickness = np.clip(3*px, .006, .023)
    valid = np.zeros(len(x), bool)
    for i in range(1, 9):
        t = i/8*np.clip(px*9, .022, .085)
        expected = z + t*d[2]
        u = x + np.rint((f*d[0]-(x+.5-w/2)*d[2])*t/expected).astype(int)
        v = y + np.rint((f*d[1]-(y+.5-h/2)*d[2])*t/expected).astype(int)
        inside = (u >= 0) & (v >= 0) & (u < w) & (v < h)
        gap = expected-depth[v.clip(0, h-1), u.clip(0, w-1)]
        valid |= inside & ((u != x) | (v != y)) & (gap > .0005) & (gap <= thickness+.0001)
    return int((~valid).sum())


def contact_receivers(mask, visible, ids):
    mist = visible == 10
    check(not (ids == 10).any() and np.array_equal(ids[~mist], visible[~mist]),
          "Mismatched contact receivers")
    check(not (mask[np.isin(ids, [0, 2, 8, 9])] < 255).any(), "Contact on sky or liquid")
    return int(np.count_nonzero(mist & (mask < 255)))


def paired(on, off, index, component, boxes=(), receiver=None):
    report, control = read(on), read(off)
    view = report["views"][index]
    check(report["contact_shadows"] and not control["contact_shadows"] and
          report["world_hash"] == control["world_hash"] and
          view["camera_pose"] == control["views"][index]["camera_pose"], "Mismatched contact pair")
    a, b = on/f"view-{index}", off/f"view-{index}"
    for name in ("id.u32.bin", "depth.f32.bin", "shadow.png", "gtao.png"):
        check(sha(a/name) == sha(b/name), f"Unrelated plane changed: {name}")
    mask = scalar(a, "contact")
    ids = np.fromfile(a/"id.u32.bin", "<u4").reshape(mask.shape)
    changed = np.any(plane(a, "rgb") != plane(b, "rgb"), axis=2)
    check(np.count_nonzero(mask < 255) == view["contact_pixels"] and not changed[mask == 255].any(),
          "Unaccounted contact pixels")
    # A rock shadow remains visible through the translucent spray. Reproject
    # against the same post-water surface sampled by the contact pass.
    surface, materials = a, ids
    if receiver is not None:
        ref = read(receiver)
        surface = receiver/f"view-{index}"
        check(report["spray_layer"] and not ref["spray_layer"] and (ids == 10).any() and
              ref["views"][index]["camera_pose"] == view["camera_pose"] and
              ref["hashes"]["binary"] == report["hashes"]["binary"] and
              all(ref[k] == report[k] for k in ("world_hash", "motion_tick", "sun_elevation_deg",
                                                "gi", "contact_shadows")) and
              sha(surface/"contact.png") == sha(a/"contact.png"), "Invalid contact control")
        materials = np.fromfile(surface/"id.u32.bin", "<u4").reshape(mask.shape)
        depth, z = [np.fromfile(p/"depth.f32.bin", "<f4").reshape(mask.shape) for p in (a, surface)]
        check(np.array_equal(depth[ids != 10], z[ids != 10]) and np.all((z == 0) | (depth <= z)),
              "Mismatched contact depth")
    behind = contact_receivers(mask, ids, materials)
    count = int((changed & (ids == component)).sum())
    check(count > 20, "No local contact response")
    invalid = slab(surface, mask, view["camera_pose"], report["sun_elevation_deg"])
    check(invalid == 0, f"{invalid} hits outside thickness limit")
    shadow = scalar(a, "shadow")
    sites = []
    for left, top, right, bottom in boxes:
        # First ground row immediately below each distinct solid silhouette.
        part = ids[top:bottom, left:right] == component
        cols = np.flatnonzero(part.any(0))
        check(len(cols) > 100, "Missing contact target")
        y = bottom-np.argmax(part[::-1, cols], axis=0)
        x = cols+left
        ground = ids[y, x] == 1
        cast = int((ground & (shadow[y, x] < 180)).sum())
        micro = int((ground & changed[y, x]).sum())
        check(cast > 30 and micro > 0, "Detached shadow or missing micro-contact")
        sites.append(dict(shadow_adjacent=cast, contact_changed=micro))
    return dict(target_changed=count, active=view["contact_pixels"], outside_slab=invalid,
                behind_spray=behind, sites=sites)


def measure(root):
    test, fixed = root/"test", root/"fixed"
    for name in ("after", "before", "pcss", "nogi", "test", "fixed", "split", "sweep", "far", "distance", "overhead",
                 "feet", "feet-off", "grass", "still"):
        data = read(root/name)
        live_metrics(data, True)
        check(data["hashes"]["binary"] == read(test)["hashes"]["binary"], "Mixed renderers")
    for name in ("river-pair", "gravel"):
        data = read(root/name)
        check(data["binary"] == read(test)["hashes"]["binary"] and data["validation"] and
              data["errors"] == data["warnings"] == data["sync"] == 0, "Invalid river capture")
    editor = root/"editor"
    report = read(editor)
    live_metrics(report, True)
    events = [json.loads(row) for row in (editor/"events.jsonl").read_text().splitlines()]
    steps = ["panel_lighting", "toggle_contacts", "toggle_csm", "toggle_csm", "toggle_contacts"]
    check([event["action"] for event in events] == steps and
          all(event["action_code"] == "OK" for event in events) and not report["clipped"],
          "Editor control failed")
    frames = [sha(editor/key/"scene.png") for key in ("start", "pcss", "legacy", "restored")]
    check(frames[0] == frames[-1] and len(set(frames)) == 3, "Editor round trip failed")
    on = read(root/"after")
    check(on["shadow_cascades"] == 3 and on["pcss"] and on["gi"] and not read(root/"nogi")["gi"]
          and read(root/"before")["shadow_cascades"] == 1 and not read(root/"before")["pcss"]
          and not read(fixed)["pcss"] and read(fixed)["shadow_cascades"] == 3, "Wrong modes")
    sharp, uniform = profile(test, 0), profile(fixed, 0)
    check(penumbra(sharp) and not penumbra(uniform), "PCSS or fixed-PCF negative failed")
    splits = [crossing(test, (1, 2), 3.6), crossing(root/"split", (0, 1, 2), 12)]
    sweep = read(root/"sweep")
    check(sweep["taa"] and sweep["taa_frames"] == 16 and len(sweep["views"]) == 17 and
          sweep["shadow_cascades"] == 3 and sweep["pcss"], "Incomplete temporal split sweep")
    dynamic = crossing(root/"sweep", range(17), 12)
    check(np.all(np.diff(dynamic["heights"]) > 0) and
          len({v["hashes"]["shadow.png"] for v in sweep["views"]}) == 17, "Frozen split sweep")
    still = read(root/"still")["views"]
    check(len(still) == 16 and all(v["hashes"] == still[0]["hashes"] for v in still), "Static crawl")
    feet = read(root/"feet")["robot"]["feet"]
    check(len(feet) == 2 and all(f["planted"] and abs(f["point_m"][2]) < .001 for f in feet),
          "Unplanted feet")
    for name in ("after", "nogi", "before", "pcss"):
        for key in ("depth.f32.bin", "id.u32.bin", "albedo.png", "normal.png"):
            check(sha(root/name/"view-0"/key) == sha(root/"after/view-0"/key), "Unmatched A/B")
    check(sha(root/"after/view-0/shadow.png") == sha(root/"nogi/view-0/shadow.png")
          != sha(root/"before/view-0/shadow.png"), "Shadow control or GI interaction")
    grass = root/"grass/view-0"
    contacts = scalar(grass, "contact")
    blades = np.fromfile(grass/"id.u32.bin", "<u4").reshape(contacts.shape) == 5
    active = int((blades & (contacts < 255)).sum())
    check(active > 100, "No grass contacts")
    return dict(profiles=sharp, negative=uniform, splits=splits, dynamic_split=dynamic,
                far_sweep=far_sweep(root/"far"), distance=distance_sweep(root/"distance"),
                overhead=overhead_sweep(root/"overhead"), static_frames=len(still),
                grass=active, rock=paired(root/"after", root/"pcss", 0, on["object_ids"]["granite"]),
                feet=paired(root/"feet", root/"feet-off", 2, 7,
                            [(235, 700, 760, 980), (865, 700, 1320, 980)]),
                gravel=paired(root/"gravel/gravel", root/"gravel/gravel-off", 0, 6,
                              [(600, 240, 900, 526), (715, 555, 1050, 720), (1100, 400, 1500, 850)]),
                rapids=paired(root/"river-pair/main", root/"river-pair/no-contacts", 0, 6,
                              receiver=root/"river-pair/receiver"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    print(json.dumps(measure(parser.parse_args().root), indent=2))
