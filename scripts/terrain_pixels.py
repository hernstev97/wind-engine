"""Independent checks of the decoded landscape attachments and calibrated camera rays."""

import json
import math
from pathlib import Path

import numpy as np

from verify_gpu import MOVING, SIZE, check, decode, read_plane, sha

EXAMPLE = Path("examples/terrain")
SCENE = EXAMPLE / "hill_and_lake.json"
EDIT = EXAMPLE / "raise_island.json"
VIEWS = EXAMPLE / "views.json"
JOINS = EXAMPLE / "joins.json"


def planes(folder):
    return read_plane(folder, "id.u32.bin", "<u4"), read_plane(folder, "depth.f32.bin", "<f4")


def world_z(pose, depth, samples):
    # Vulkan standard sample zero. Forward depth is in meters, not ray length.
    eye = np.array(pose["eye_mm"]) / 1000
    forward = np.array(pose["target_mm"]) / 1000 - eye
    forward /= np.linalg.norm(forward)
    up_z = math.hypot(*forward[:2])
    row = (np.arange(SIZE[1]) + {1: .5, 4: .125}[samples]) / SIZE[1]
    slope = (1 - 2 * row) * math.tan(math.radians(pose["vertical_fov_deg"] / 2))
    return eye[2] + depth * (forward[2] + slope[:, None] * up_z)


def verify_views(folder, report):
    poses = json.loads(VIEWS.read_text())["views"]
    lake = next(c for c in json.loads(SCENE.read_text())["commands"] if c["op"] == "lake")
    checks = []
    tower = report["object_ids"]["tower"]
    check(report["camera_pose"] == report["views"][0]["camera_pose"], "Hero pose mismatch")
    for index, (view, pose) in enumerate(zip(report["views"], poses, strict=True)):
        where = folder / f"view-{index}"
        camera = view["camera_pose"]
        for key in ["eye", "target"]:
            check(np.allclose(camera[key + "_m"], np.array(pose[key + "_mm"]) / 1000), "Pose changed")
        check(not camera["metric_grid"] and camera["vertical_fov_deg"] == pose["vertical_fov_deg"],
              "Wrong camera mode or FOV")
        ids, depth = planes(where)
        check(np.isfinite(depth).all() and np.array_equal(ids == 0, depth == 0), "ID/depth disagreement")
        check(depth[ids != 0].min() > .2 and depth.max() < 100, "Invalid depth or camera obstruction")
        keys, counts = np.unique(ids, return_counts=True)
        measured = {str(k): int(n) for k, n in zip(keys, counts) if k}
        check(measured == view["visible_pixels"] and set(keys) <= {0, 1, 2, tower, tower | MOVING},
              "Visibility counter or ID mismatch")
        if index == 0:
            check(measured[str(tower | MOVING)] > 500, "Rotor hidden")
        labels = decode(where / "id.png")
        for key, color in [(0, [0, 0, 0]), (1, [39, 57, 78]), (2, [54, 211, 199])]:
            check((labels[ids == key] == color).all(), "ID visualization disagrees with UInt32")
        for name in ("rgb", "depth", "normal", "lighting", "albedo", "roughness"):
            image = decode(where / f"{name}.png")
            check(np.ptp(image) > 40 and image.std() > 4, f"Inactive {name} attachment")
        water = ids == 2
        wet = decode(where / "wetness.png")[:, :, 0] >= 128
        rock = decode(where / "triplanar_rock.png")[:, :, 0] >= 250
        check(not np.any((wet | rock) & (ids != 1)), "Material mask outside terrain")
        check(int(water.sum()) == view["water_pixels"] and int(wet.sum()) == view["wet_pixels"]
              and int(rock.sum()) == view["triplanar_rock_pixels"], "Active pixel count mismatch")
        check(water.sum() > [30000, 1000, 100000][index] and wet.sum() > [3000, 500, 5000][index]
              and rock.sum() > [10000, 100000, 5000][index] and view["reflected_pixels"] > 500,
              "Inactive lake, shoreline, rock or reflection")
        check(view["visible_draws"] > 0 and view["gpu_ms"] > 0, "Empty GPU pass")
        delta = world_z(pose, depth, report["samples"]) * 1000 - lake["water_level_mm"]
        error = float(np.quantile(np.abs(delta[water]), .99))
        check(error < 2, f"Water plane P99 error {error:.3f} mm")
        near = (delta[wet] >= -10) & (delta[wet] <= lake["wet_band_mm"] + 10)
        check(near.mean() > .98, "Wet mask displaced from shoreline")
        checks.append({"view": index, "visible": measured, "level_p99_error_mm": error,
                       "wet_pixels_in_band_fraction": float(near.mean()), "wet": int(wet.sum()),
                       "rock": int(rock.sum()), "reflected": view["reflected_pixels"],
                       "files_sha256": {file.name: sha(file) for file in sorted(where.iterdir())}})
    check(len({c["files_sha256"]["rgb.png"] for c in checks}) == 3, "Repeated views")
    return checks


def compare_effect(effect, on, off, view):
    ids, depth = planes(on)
    other, below = planes(off)
    changed = np.any(decode(on / "rgb.png") != decode(off / "rgb.png"), axis=2)
    if effect != "water":
        check(np.array_equal(ids, other) and np.array_equal(depth, below), f"{effect} changed geometry")
    result = {"changed_rgb": int(changed.sum())}
    if effect == "water":
        pool = ids == 2
        check(view["water_pixels"] == 0 and not (other == 2).any() and (other[pool] == 1).all(),
              "Removing the water must expose the bed")
        gap = float(np.median(below[pool] - depth[pool]))
        check(gap > .03 and changed[pool].mean() > .98, "Water without depth or color change")
        result["median_bed_behind_m"] = gap
    elif effect == "reflections":
        check(view["reflected_pixels"] == 0 and changed[ids == 2].sum() > 500, "Missing reflection")
    elif effect == "wetness":
        wet = decode(on / "wetness.png")[:, :, 0] >= 180
        check(view["wet_pixels"] == 0 and wet.sum() > 250 and changed[wet].mean() > .95,
              "Inactive wet band")
        for name in ("roughness", "albedo"):
            a, b = [float(decode(d / f"{name}.png")[wet].mean()) for d in (on, off)]
            check(a < .8 * b, f"No reduction in {name}")
            result[name + "_wet_dry_u8"] = [a, b]
    else:
        rock = decode(on / "triplanar_rock.png")[:, :, 0] >= 250
        check(view["triplanar_rock_pixels"] == 0 and changed[rock].mean() > .9, "No rock response")
    return result


def compare_projection(on, off):
    result = []
    for i in range(3):
        ratios = []
        for where in (on, off):
            folder = where / f"view-{i}"
            # Same 400 x 280 central rock patch, viewed normal to the 79.9 degree slope.
            ids, depth = planes(folder)
            check((ids[130:410, 280:680] == 1).all(), "Cone test missed the rock face")
            a = decode(folder / "albedo.png")[130:410, 280:680].mean(axis=2)
            dx, dy = [float(np.diff(a, axis=j).std()) for j in (1, 0)]
            check(dx > 1, "Missing horizontal grain")
            ratios.append(dy / dx)
        for name in ("depth.f32.bin", "id.u32.bin"):
            check(sha(on / f"view-{i}" / name) == sha(off / f"view-{i}" / name), "Cone geometry changed")
        check(.75 < ratios[0] < 1.33 and ratios[1] < .45, "Steep projection failed stretch control")
        result.append({"view": i, "triplanar_dy_dx": ratios[0], "xy_only_dy_dx": ratios[1]})
    return result
