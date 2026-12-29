"""Independent readback checks for the measured outdoor reference. CPU only."""
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

from verify_gpu import MOVING, SIZE, check, decode, live_metrics, read_plane, sha

SCENE = Path("examples/pbr/scene.json")
VIEWS = SCENE.with_name("views.json")
PLANES = ("rgb", "albedo", "normal", "roughness", "shadow", "gtao", "depth", "id", "lighting")
RAW = {"depth.f32.bin", "id.u32.bin", "hdr.rgba16f.bin"}
EFFECTS = ("gtao", "shadows", "sky", "agx", "normal_maps", "specular")


def fixed_lighting(report):
    """The measured WIND-2 target excludes later light transport and lens effects."""
    check(all(report[key] is False for key in ("gi", "fog", "clouds", "bloom", "auto_exposure")),
          "Calibration must use fixed lighting")
    check(report["views"], "Missing calibration views")
    for view in report["views"]:
        check(all(type(view[key]) is int and view[key] == 0 for key in
                  ("gi_pixels", "fog_froxels", "bloom_levels", "exposure_samples")) and
              type(view["exposure"]) in (int, float) and view["exposure"] == 1,
              "Unexpected light transport or exposure in calibration")


def hdr(folder):
    raw = np.fromfile(folder / "hdr.rgba16f.bin", "<f2")
    check(raw.size == 4 * math.prod(SIZE), "Invalid FP16 plane")
    return raw.reshape(*SIZE[::-1], 4).astype(np.float32)


def motion(report):
    check(report["playing"] and report["changed_moving_pixels"] > 100 and
          report["displacement_m"] > .01 and report["motion_sample_ticks"] == 3,
          "No measurable sphere travel")
    tick = report["motion_tick"]
    y = lambda t: .27 * math.sin(t * math.tau / 240)
    check(abs(report["displacement_m"] - abs(y(tick+3)-y(tick))) < 1e-5, "Incorrect sphere travel")


def vertical_rays(pose):
    eye = np.array(pose["eye_mm"]) / 1000
    forward = np.array(pose["target_mm"]) / 1000 - eye
    forward /= np.linalg.norm(forward)
    up_z = math.sqrt(1 - forward[2]**2)
    slope = (1 - 2 * (np.arange(SIZE[1])+.5) / SIZE[1]) * math.tan(math.radians(pose["vertical_fov_deg"]/2))
    return eye[2], forward[2] + slope * up_z, up_z


def ground_error(depth, ids, pose):
    eye_z, rays, up_z = vertical_rays(pose)
    prediction = -eye_z / rays
    sample = (ids == 1) & (depth < 8)
    check(sample.sum() > 20000, "Too few ground hits")
    # Sample zero in 4x MSAA may lie up to half a pixel from the pixel center.
    delta = abs(depth - prediction[:, None])
    tolerance = .001 + depth**2 * up_z * math.tan(math.radians(pose["vertical_fov_deg"]/2)) / (SIZE[1]*eye_z)
    check(np.quantile((delta/tolerance)[sample], .99) < 1.05, "Ground ray and D32 depth disagree")
    return float(np.quantile(delta[sample], .99))


def verify_views(folder, report):
    check(report["scan"] and all(report[key] for key in EFFECTS) and report["sun_elevation_deg"] == 25,
          "Inactive PBR effect or wrong solar elevation")
    check(report["camera_pose"] == report["views"][0]["camera_pose"], "Hero pose mismatch")
    objects = report["object_ids"]
    moving = {"porcelain-05", "copper-05", "copper-85"}
    expected = {value | (MOVING if name in moving else 0) for name, value in objects.items()} | {1}
    poses = json.loads(VIEWS.read_text())["views"]
    results = []
    for index, (view, pose) in enumerate(zip(report["views"], poses, strict=True)):
        where = folder / f"view-{index}"
        for key in ("eye", "target"):
            check(np.allclose(view["camera_pose"][key+"_m"], np.array(pose[key+"_mm"])/1000),
                  "Camera moved")
        check(view["camera_pose"]["vertical_fov_deg"] == pose["vertical_fov_deg"], "FOV mismatch")
        z = read_plane(where, "depth.f32.bin", "<f4")
        ids = read_plane(where, "id.u32.bin", "<u4")
        check(np.isfinite(z).all() and (z >= 0).all() and np.array_equal(ids == 0, z == 0),
              "Depth and ID disagree")
        unique, counts = np.unique(ids, return_counts=True)
        measured = {str(i): int(n) for i, n in zip(unique, counts) if i}
        check(measured == view["visible_pixels"] and set(map(int, measured)) <= expected,
              "Visibility counter or ID mismatch")
        check(view["visible_draws"] > 1 and view["gpu_ms"] > 0 and
              measured.get(str(objects["rock"]), 0) > 5000, "Scan is missing")
        if index == 0:
            check(set(map(int, measured)) == expected and min(measured.values()) > 500,
                  "Incomplete calibration row")
        check(np.count_nonzero(ids & MOVING) > 500, "Motion is occluded")
        files = {f.name: sha(f) for f in where.iterdir()}
        check(set(files) == RAW | {"contact.png"} | {key + ".png" for key in PLANES} == set(view["hashes"]),
              "Missing or unexpected output")
        contact = decode(where / "contact.png")[:, :, 0]
        check(view["contact_pixels"] == np.count_nonzero(contact < 255) > 0 and
              np.all(contact[ids == 0] == 255), "Invalid contact coverage")
        images = {name: decode(where / (name+".png")) for name in PLANES}
        for name, image in images.items():
            check(np.ptp(image) > 40 and image.std() > 3, f"Inactive {name} attachment")
        colors = set()
        for key in unique:
            pixels = images["id"][ids == key]
            check((pixels == pixels[0]).all(), "Unstable object color")
            colors.add(tuple(pixels[0]))
        check(len(colors) == len(unique), "Ambiguous object colors")
        linear = hdr(where)
        check(np.isfinite(linear).all() and linear.min() >= 0 and linear[:, :, 3].max() == 1,
              "Bad linear scene radiance")
        ao = images["gtao"][:, :, 0]
        shadow = images["shadow"][:, :, 0]
        penumbra = int(np.count_nonzero((ids == 1) & (shadow > 5) & (shadow < 250)))
        check(penumbra > 500, "Missing filtered shadow transitions on the ground")
        check(np.all(ao[ids == 0] == 255) and np.all(ao[linear[:, :, 3] < 1] == 255),
              "GTAO darkened air or a partially covered edge")
        check(view["gtao_pixels"] == int(np.count_nonzero(ao < 252)) > 2500 and
              view["shadow_pixels"] == int(np.count_nonzero((shadow < 250) & (linear[:, :, 3] == 1))) > 500 and
              view["hdr_highlight_pixels"] == int(np.count_nonzero(linear[:, :, :3].max(2) > 1)) > 100 and
              view["mapped_normal_pixels"] > 5000, "Inactive or inconsistent effect counters")
        if index == 0:
            for name, key in objects.items():
                sample = (ids & (MOVING-1)) == key
                if name == "gray":
                    gray = np.median(images["albedo"][sample], axis=0)
                    check(max(abs(gray - 255*(1.055*.18**(1/2.4)-.055))) < 1, "18% card mismatch")
                elif name != "rock":
                    rough = int(name.split("-")[1])/100
                    check(abs(np.median(images["roughness"][:, :, 0][sample])/255 - rough) < .003,
                          f"{name}: wrong material")
            scan_rough = np.median(images["roughness"][:, :, 0][ids == objects["rock"]])
            check(scan_rough > .5 * 255, "Unexpected glossy scan")
        if index == 2:
            check(np.count_nonzero((ids == 0) & (linear[:, :, 0] > 1000)) >= 8, "Missing solar disk")
        results.append({"view": index, "ground_depth_p99_error_m": ground_error(z, ids, pose),
                        "partial_shadow_ground_pixels": penumbra,
                        "files_sha256": files})
    check(len({c["files_sha256"]["rgb.png"] for c in results}) == 3, "Repeated views")
    return results


def contact_check(on, off, rock_id, index):
    ids = read_plane(on, "id.u32.bin", "<u4")
    rock = ids == rock_id
    # Select the actual foot of the scan, excluding ground along its upper silhouette.
    eye_z, rays, _ = vertical_rays(json.loads(VIEWS.read_text())["views"][index])
    elevation = eye_z + rays[:, None] * read_plane(on, "depth.f32.bin", "<f4")
    near = Image.fromarray(rock & (elevation < .08)).convert("L").filter(ImageFilter.MaxFilter(21))
    ground = (ids == 1) & (np.asarray(near) != 0)
    visibility = decode(on / "gtao.png")[:, :, 0]
    cavities = rock & (visibility < 145)
    delta = decode(off / "rgb.png").astype(np.int16) - decode(on / "rgb.png")
    check(np.all(decode(off / "gtao.png") == 255) and not delta[ids == 0].any(),
          "Inactive toggle or sky halo")
    check(delta.min() >= -1, "AO significantly brightens a channel")
    result = {"sky_pixels_changed": int(np.count_nonzero(delta[ids == 0])), "contact_height_m": .08}
    for name, mask in (("ground_within_10px", ground), ("rock_cavities", cavities)):
        stats = {"sample_pixels": int(mask.sum()), "mean_visibility": float(visibility[mask].mean()/255),
                 "mean_drop_rgb8": float(delta[mask].mean()),
                 "darker_by_4_or_more": int(np.count_nonzero(delta[mask].max(1) >= 4))}
        check(stats["sample_pixels"] > 1000 and stats["darker_by_4_or_more"] > 500
              and stats["mean_drop_rgb8"] > 1, f"No contact effect at {name}")
        result[name] = stats
    return result


def check_sun(folder, degrees, rock):
    pose = json.loads(VIEWS.read_text())["views"][2]
    forward = (np.array(pose["target_mm"]) - pose["eye_mm"]).astype(float)
    forward /= np.linalg.norm(forward)
    side = np.cross(forward, [0, 0, 1])
    side /= np.linalg.norm(side)
    angle = math.radians(degrees)
    ray = np.array([-.8 * math.cos(angle), -.6 * math.cos(angle), math.sin(angle)])
    f = SIZE[1]/(2 * math.tan(math.radians(pose["vertical_fov_deg"]/2)))
    expected = (np.array(SIZE)-1)*.5 + f*np.array([ray@side, -ray@np.cross(side,forward)])/(ray@forward)
    col, row = np.rint(expected).astype(int)
    ids = read_plane(folder, "id.u32.bin", "<u4")
    y, x = np.nonzero((hdr(folder)[:, :, 0] > 1000) & (ids == 0))
    if degrees == 10:
        check(ids[row, col] == rock and len(y) == 0, "Sun disk shines through the scan")
        return {"predicted": expected.tolist(), "occluded_by": rock}
    check(ids[row, col] == 0 and len(y) > 8, "Sun disk missing")
    observed = [float(x.mean()), float(y.mean())]
    check(math.dist(observed, expected) < 1, "Detached solar disk")
    return {"predicted": expected.tolist(), "observed": observed}


def controls(proof, reference):
    results = {}
    for key in (*EFFECTS, "sun_21", "sun_18", "sun_15", "sun_10"):
        solar = key.startswith("sun_")
        degrees = int(key[4:]) if solar else 25
        option = ("--sun-deg", str(degrees)) if solar else ("--no-"+key.replace("_", "-"),)
        label = f"sun-{degrees}" if solar else key.replace("_", "-")+"-off"
        folder = proof.out / label
        report, _ = proof.capture(SCENE, folder, "--tick", "0", "--validate", *option)
        live_metrics(report, validated=True)
        check(report["world_hash"] == reference["world_hash"] and
              report["sun_elevation_deg"] == degrees and
              all(report[k] == (k != key) for k in EFFECTS), f"Invalid {label} control")
        records = []
        for i, view in enumerate(report["views"]):
            on, off = proof.out / f"before/view-{i}", folder / f"view-{i}"
            same = ["depth.f32.bin", "id.u32.bin", "albedo.png", "roughness.png"]
            if key != "normal_maps":
                same += ["normal.png"]
            if not solar and key != "shadows":
                same += ["shadow.png"]
            if key != "gtao":
                same += ["gtao.png"]
            if key == "agx":
                same += ["hdr.rgba16f.bin"]
            check(all(sha(off / name) == sha(on / name) for name in same),
                  f"Unrelated buffer changed for {label}")
            changed = np.any(decode(off / "rgb.png") != decode(on / "rgb.png"), axis=2)
            result = {"view": i, "changed_rgb_pixels": int(changed.sum()),
                      "matching_planes": same, "rgb_sha256": sha(off / "rgb.png")}
            check(result["changed_rgb_pixels"] > 1000, f"Inactive {label} in view {i}")
            if key == "gtao":
                check(view["gtao_pixels"] == 0, "Disabled GTAO still active")
                result.update(contact_check(on, off, reference["object_ids"]["rock"], i))
            if key == "shadows":
                check(view["shadow_pixels"] == 0, "Disabled PCF still active")
            if key == "normal_maps":
                check(view["mapped_normal_pixels"] == 0, "Disabled detail normals still active")
            if key == "specular" and i == 0:
                # Metallic surfaces have no Lambert term. Exclude subpixel boundary outliers.
                ids = read_plane(off, "id.u32.bin", "<u4") & (MOVING - 1)
                radiance = hdr(off)[:, :, :3]
                result["median_diffuse_radiance"] = {}
                for name, identity in reference["object_ids"].items():
                    if name.startswith(("porcelain-", "copper-")):
                        median = float(np.median(radiance[ids == identity]))
                        result["median_diffuse_radiance"][name] = median
                        check(median == 0 if name.startswith("copper-") else median > .05,
                              f"Wrong diffuse response without specular: {name}")
            if key == "sky":
                lin = hdr(on)
                air = lin[:, :, 3] == 0
                shadow = (lin[:, :, 3] == 1) & (decode(on / "shadow.png")[:, :, 0] == 0)
                check(not hdr(off)[air, :3].any() and changed[shadow].sum() > 200,
                      "Sky does not illuminate cast shadows")
                result["darkened_shadow_pixels"] = int(changed[shadow].sum())
            if solar:
                check(sha(on / "shadow.png") != sha(off / "shadow.png"), "Static shadow map")
                if i == 2:
                    result["sun"] = check_sun(off, degrees, reference["object_ids"]["rock"])
                    result["reference_sun"] = check_sun(on, 25, reference["object_ids"]["rock"])
            records.append(result)
        results[label] = records
    return results


def compare_reference(folder, reference):
    """Measure full-frame AgX residual and stratify Cycles error by object."""
    import PyOpenColorIO as ocio
    cycles = json.loads((reference / "cycles.json").read_text())
    views = json.loads(VIEWS.read_text())["views"]
    check(cycles["engine"] == "CYCLES" and cycles["device"] == "CPU" and cycles["samples"] >= 128
          and cycles["view_transform"] == "AgX" and cycles["look"] == "None"
          and cycles["camera"] == views[0] and cycles.get("rear_camera") == views[2]
          and cycles["sun_elevation_deg"] == 25 and cycles["gpu_device_nodes"] == [],
          "Expected front and rear CPU Cycles views from render_reference.py")
    hashes = json.loads((reference / "inputs.json").read_text())
    check(all(sha(Path(path)) == pin for path, pin in hashes.items()), "Stale reference input")
    version = ".".join(cycles["blender"].split(".")[:2])
    path = Path("/usr/share/blender") / version / "datafiles/colormanagement/config.ocio"
    config = ocio.Config.CreateFromFile(str(path))
    transform = config.getProcessor("Linear Rec.709", "sRGB", "AgX", ocio.TRANSFORM_DIR_FORWARD)
    cpu = transform.getDefaultCPUProcessor()
    comparisons = []
    for index in range(3):
        where = folder / f"view-{index}"
        values = hdr(where)[:, :, :3].copy(order="C")
        cpu.applyRGB(values)
        error = abs(np.clip(values * 255, 0, 255) - decode(where / "rgb.png"))
        p50, p95, p99, peak = np.percentile(error, [50, 95, 99, 100])
        check(p95 < 2 and p99 < 3 and peak < 8, "AgX differs from the Blender display transform")
        comparisons.append({"view": index, "median": float(p50), "p95": float(p95), "p99": float(p99),
                            "max": float(peak)})
    where = folder / "view-0"
    ids = read_plane(where, "id.u32.bin", "<u4") & (MOVING-1)
    report = json.loads((folder / "report.json").read_text())
    rgb = decode(where / "rgb.png").astype(np.float32)
    target = decode(reference / "cycles.png").astype(np.float32)
    delta = abs(rgb-target)
    groups = {}
    masks = {k: ids == i for k, i in dict(sky=0, ground=1, **report["object_ids"]).items()}
    masks["rock_shadow"] = masks["rock"] & (decode(where / "shadow.png")[:, :, 0] < 3)
    for name, mask in masks.items():
        check(mask.sum() > 1000, f"Missing {name}")
        groups[name] = {"pixels": int(mask.sum()), "vulkan_mean_rgb8": rgb[mask].mean(0).tolist(),
                        "cycles_mean_rgb8": target[mask].mean(0).tolist(), "mae_rgb8": float(delta[mask].mean())}
    check(groups["rock"]["mae_rgb8"] < 15 and groups["gray"]["mae_rgb8"] < 8 and
          groups["sky"]["mae_rgb8"] < 4 and delta.mean() < 12, "Uncalibrated Cycles comparison")
    return {"ocio_config_sha256": sha(path), "agx_absolute_error_rgb8": comparisons,
            "cycles_sha256": sha(reference / "cycles.png"), "cycles_by_id": groups,
            "hero_mae_rgb8": float(delta.mean())}
