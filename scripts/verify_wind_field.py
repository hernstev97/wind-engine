#!/usr/bin/env python3
"""Verify WIND-21 shared 3D GPU wind field, obstacle wind-shadow (Lee-zone),
synchronized grass/water/spray gust response, negative controls, and organic 4K ground blending.
100% windowless (zero desktop windows) with offline --check replay support.
"""

import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import sys

import numpy as np
from PIL import Image

from editor_window import check, safe_gpu, save, sha
from headless_window import audit_native_tests, without_display

SHOWCASE_PROBES = [
    ("open_luv", [6500, -1500, -800]),
    ("boulder_lee", [-1500, -3800, 1300]),
    ("boulder_aloft", [-1500, -3800, 5200]),
    ("meadow_boulder_lee", [3850, 5250, -1050]),
    ("canyon_lee", [-2500, 7600, 2500]),
    ("waterfall_gust", [1200, -1800, 1000]),
]

ROBOT_PROBES = [
    ("hill_luv", [-14400, -200, 2200]),
    ("ridge_lee", [-2600, 12000, 1800]),
    ("ridge_aloft", [-2600, 12000, 9500]),
    ("lake_lee", [-2200, 1200, -660]),
    ("rock_luv", [2200, -4600, -300]),
    ("rock_lee", [5100, -3000, -300]),
]

ROBOT_VIEWS = {
    "schema": 1,
    "views": [
        {
            "eye_mm": [-12000, -14500, 7500],
            "target_mm": [-3000, 0, 500],
            "vertical_fov_deg": 48,
        },
        {
            "eye_mm": [-7500, -6800, 2600],
            "target_mm": [-4500, 100, 100],
            "vertical_fov_deg": 45,
        },
        {
            "eye_mm": [10500, -14000, 7200],
            "target_mm": [0, 0, 400],
            "vertical_fov_deg": 48,
        },
    ],
}


def load_json(path: Path):
    return json.loads(path.read_text())


def read_rgb(folder: Path, name: str = "rgb.png") -> np.ndarray:
    return np.asarray(Image.open(folder / name).convert("RGB"), dtype=np.float32)


def read_ids(folder: Path, shape: tuple[int, int]) -> np.ndarray:
    return np.fromfile(folder / "id.u32.bin", dtype="<u4").reshape(shape)


def probe_map(report: dict, spec: list[tuple[str, list[int]]]) -> dict[str, dict]:
    probes = report["views"][0].get("wind_probes", [])
    check(len(probes) == len(spec), f"Expected {len(spec)} wind_probes, got {len(probes)}")
    out = {}
    for (name, pos_mm), item in zip(spec, probes, strict=True):
        vel = item["velocity_m_s"]
        speed = math.sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2])
        out[name] = {
            "position_m": [c * 0.001 for c in pos_mm],
            "velocity_m_s": vel,
            "speed_m_s": round(speed, 4),
            "shelter": round(float(item["shelter"]), 4),
        }
    return out


def spray_downwind_drift(folder_a: Path, folder_b: Path, pose: dict, wind_vel: list[float]) -> dict:
    """Reconstruct 3D world-space spray pixels (id==10) and measure downwind leading-edge drift along wind_vel."""
    w_vec = np.asarray(wind_vel, dtype=np.float64)
    speed = float(np.linalg.norm(w_vec))
    check(speed > 0.1, f"Zero wind vector for downwind drift: {wind_vel}")
    u_wind = w_vec / speed
    eye = np.asarray(pose["eye_m"], dtype=np.float64)
    tgt = np.asarray(pose["target_m"], dtype=np.float64)
    fwd = tgt - eye
    fwd /= np.linalg.norm(fwd)
    right = np.cross(fwd, np.array([0.0, 0.0, 1.0]))
    right /= np.linalg.norm(right)
    up = np.cross(right, fwd)
    sy = math.tan(math.radians(float(pose["vertical_fov_deg"])) * 0.5)

    def proj_stats(folder: Path) -> tuple[int, float, float]:
        rgb = Image.open(folder / "rgb.png")
        W, H = rgb.size
        sx = sy * (W / H)
        ids = np.fromfile(folder / "id.u32.bin", dtype="<u4").reshape((H, W))
        dep = np.fromfile(folder / "depth.f32.bin", dtype="<f4").reshape((H, W))
        ys, xs = np.where((ids == 10) & (dep > 0.1) & (dep < 25.0))
        check(len(xs) > 1000, f"Too few spray pixels in {folder}: {len(xs)}")
        ndc_x = ((xs + 0.5) / W) * 2.0 - 1.0
        ndc_y = 1.0 - ((ys + 0.5) / H) * 2.0
        z = dep[ys, xs].astype(np.float64)
        pts = (eye[None, :] + z[:, None] * (
            fwd[None, :] + (ndc_x * sx)[:, None] * right[None, :] + (ndc_y * sy)[:, None] * up[None, :]
        ))
        proj = pts @ u_wind
        return int(len(xs)), float(proj.mean()), float(np.percentile(proj, 90))

    n_a, mean_a, p90_a = proj_stats(folder_a)
    n_b, mean_b, p90_b = proj_stats(folder_b)
    return {
        "pixels_wind": n_a,
        "pixels_calm": n_b,
        "plume_expansion_ratio": round(n_a / max(1, n_b), 4),
        "downwind_mean_wind_m": round(mean_a, 4),
        "downwind_mean_calm_m": round(mean_b, 4),
        "downwind_mean_delta_m": round(mean_a - mean_b, 4),
        "downwind_p90_wind_m": round(p90_a, 4),
        "downwind_p90_calm_m": round(p90_b, 4),
        "downwind_p90_delta_m": round(p90_a - p90_b, 4),
    }


def domain_diff(dir_a: Path, dir_b: Path, obj_id: int) -> dict:
    rgb_a = read_rgb(dir_a)
    rgb_b = read_rgb(dir_b)
    ids_a = read_ids(dir_a, rgb_a.shape[:2])
    ids_b = read_ids(dir_b, rgb_b.shape[:2])
    mask = (ids_a == obj_id) | (ids_b == obj_id)
    count = int(np.count_nonzero(mask))
    if count == 0:
        return {"pixels": 0, "mean_rgb_diff": 0.0, "changed_pixels": 0}
    diff = np.abs(rgb_a - rgb_b).mean(axis=2)
    changed = int(np.count_nonzero((diff >= 1.5) & mask))
    result = {
        "pixels": count,
        "mean_rgb_diff": float(diff[mask].mean()),
        "changed_pixels": changed,
    }
    mask_a = ids_a == obj_id
    mask_b = ids_b == obj_id
    result["pixels_a"] = int(mask_a.sum())
    result["pixels_b"] = int(mask_b.sum())
    if mask_a.any() and mask_b.any():
        _, xa = np.where(mask_a)
        _, xb = np.where(mask_b)
        result["centroid_x_a"] = float(xa.mean())
        result["centroid_x_b"] = float(xb.mean())
        result["centroid_dx_px"] = float(xa.mean() - xb.mean())
        depth_a = np.fromfile(dir_a / "depth.f32.bin", dtype="<f4").reshape(rgb_a.shape[:2])
        depth_b = np.fromfile(dir_b / "depth.f32.bin", dtype="<f4").reshape(rgb_b.shape[:2])
        result["mean_depth_a_m"] = float(depth_a[mask_a].mean())
        result["mean_depth_b_m"] = float(depth_b[mask_b].mean())
        result["depth_delta_m"] = float(depth_a[mask_a].mean() - depth_b[mask_b].mean())
    return result


def path_border_smoothness(view_dir: Path) -> dict:
    albedo = read_rgb(view_dir, "albedo.png")
    ids = read_ids(view_dir, albedo.shape[:2])
    path_mask = ids == 3
    terrain_mask = ids == 1
    check(int(path_mask.sum()) > 500 and int(terrain_mask.sum()) > 5000,
          "Path or terrain pixels missing in organic ground check")
    jumps = []
    for dy, dx in ((0, 1), (1, 0)):
        a = ids[:-dy or None, :-dx or None]
        b = ids[dy:, dx:]
        border = ((a == 3) & (b == 1)) | ((a == 1) & (b == 3))
        if border.any():
            alb_a = albedo[:-dy or None, :-dx or None]
            alb_b = albedo[dy:, dx:]
            step = np.linalg.norm(alb_a[border] - alb_b[border], axis=1)
            jumps.append(step)
    all_jumps = np.concatenate(jumps) if jumps else np.array([], dtype=np.float32)
    check(all_jumps.size > 100, "Too few path-to-terrain border pixels")
    return {
        "path_pixels": int(path_mask.sum()),
        "border_edges": int(all_jumps.size),
        "median_albedo_step_rgb8": float(np.median(all_jumps)),
        "p90_albedo_step_rgb8": float(np.percentile(all_jumps, 90)),
    }


def run_capture(binary: Path, env: dict, args: list[str], out_dir: Path) -> dict:
    cmd = [str(binary), *args, "--out", str(out_dir)]
    proc = subprocess.run(cmd, env=env, text=True, capture_output=True, check=False, timeout=180)
    check(proc.returncode == 0,
          f"rendercheck failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stderr[-600:]}")
    report = load_json(out_dir / "report.json")
    safe_gpu(report, True)
    return report


def collect(out: Path, binary: Path):
    out.mkdir(parents=True, exist_ok=True)
    save(out / "meta.json", {"schema": 1, "binary_sha256": sha(binary)})
    env = without_display(os.environ)
    vk_layer = Path(".cache/deps/validation/share/vulkan/explicit_layer.d")
    if vk_layer.is_dir():
        env["VK_LAYER_PATH"] = str(vk_layer.resolve())

    showcase_probes_file = out / "showcase_probes.json"
    robot_probes_file = out / "robot_probes.json"
    robot_views_file = out / "robot_views.json"
    save(showcase_probes_file, {"schema": 1, "probes": [p for _, p in SHOWCASE_PROBES]})
    save(robot_probes_file, {"schema": 1, "probes": [p for _, p in ROBOT_PROBES]})
    save(robot_views_file, ROBOT_VIEWS)

    base_showcase = [
        "capture", "--headless", "--showcase", "--quality", "native",
        "--validate", "--wind-probes", str(showcase_probes_file),
    ]
    run_capture(binary, env, [*base_showcase, "--tick", "300"], out / "showcase_wind")
    run_capture(binary, env, [*base_showcase, "--tick", "300", "--no-wind"], out / "showcase_calm")
    run_capture(binary, env, [*base_showcase, "--tick", "300", "--no-wind-shelter"],
                out / "showcase_no_shelter")
    run_capture(binary, env, [*base_showcase, "--tick", "600"], out / "showcase_trough")

    base_robot = [
        "capture", "examples/robot/scene.json", "--grass", "--views", str(robot_views_file),
        "--validate", "--wind-probes", str(robot_probes_file),
    ]
    run_capture(binary, env, [*base_robot, "--tick", "120"], out / "robot_wind")
    run_capture(binary, env, [*base_robot, "--tick", "120", "--no-wind-shelter"],
                out / "robot_no_shelter")
    run_capture(binary, env, [*base_robot, "--tick", "120", "--no-wind"], out / "robot_calm")

    base_valley = [
        "capture", "examples/valley/scene.json", "--views", "examples/valley/views.json",
        "--tick", "0", "--validate",
    ]
    run_capture(binary, env, base_valley, out / "valley_triplanar")
    run_capture(binary, env, [*base_valley, "--no-triplanar"], out / "valley_no_triplanar")


def verify(out: Path, *, check_only: bool = False) -> dict:
    # 1. Showcase synchronous gust correlation & boulder/cliff Lee-zone
    rep_wind = load_json(out / "showcase_wind/report.json")
    rep_calm = load_json(out / "showcase_calm/report.json")
    rep_noshel = load_json(out / "showcase_no_shelter/report.json")
    rep_trough = load_json(out / "showcase_trough/report.json")

    for rep in (rep_wind, rep_calm, rep_noshel, rep_trough):
        safe_gpu(rep, True)
        check(rep["vram_peak_bytes"] <= 4 * 1024**3, f"VRAM cap exceeded: {rep['vram_peak_bytes']}")

    check(rep_wind["wind"] is True and rep_wind["wind_shelter"] is True, "Wind/shelter not enabled")
    check(rep_calm["wind"] is False, "Calm negative control still had wind enabled")
    check(rep_noshel["wind"] is True and rep_noshel["wind_shelter"] is False,
          "No-shelter negative control still had wind_shelter enabled")
    check(rep_wind["grass"]["valid"] >= 100000 and rep_wind["grass"]["drawn"] >= 10000,
          f"Missing active meadow grass: {rep_wind['grass']}")

    p_wind = probe_map(rep_wind, SHOWCASE_PROBES)
    p_calm = probe_map(rep_calm, SHOWCASE_PROBES)
    p_noshel = probe_map(rep_noshel, SHOWCASE_PROBES)
    p_trough = probe_map(rep_trough, SHOWCASE_PROBES)

    # Calm negative control: exact 0.000 m/s everywhere.
    for name, p in p_calm.items():
        check(p["speed_m_s"] == 0.0, f"Calm probe {name} non-zero: {p['speed_m_s']}")

    # Synchronous 3-domain gust correlation (grass, water, waterfall spray, sheet).
    v_wind = out / "showcase_wind/view-0"
    v_calm = out / "showcase_calm/view-0"
    v_noshel = out / "showcase_no_shelter/view-0"
    v_trough = out / "showcase_trough/view-0"

    corr_grass = domain_diff(v_wind, v_calm, 5)
    corr_water = domain_diff(v_wind, v_calm, 2)
    corr_spray = domain_diff(v_wind, v_calm, 10)
    corr_spray_side = domain_diff(out / "showcase_wind/view-1", out / "showcase_calm/view-1", 10)
    corr_sheet = domain_diff(v_wind, v_calm, 9)
    gust_vel = p_wind["waterfall_gust"]["velocity_m_s"]
    corr_spray.update(spray_downwind_drift(v_wind, v_calm, rep_wind["views"][0]["camera_pose"], gust_vel))
    corr_spray_side.update(spray_downwind_drift(
        out / "showcase_wind/view-1", out / "showcase_calm/view-1",
        rep_wind["views"][1]["camera_pose"], gust_vel))

    check(corr_grass["mean_rgb_diff"] >= 2.0 and corr_grass["changed_pixels"] > 2000,
          f"Weak grass wind response: {corr_grass}")
    check(corr_water["mean_rgb_diff"] >= 2.0 and corr_water["changed_pixels"] > 1000,
          f"Weak water wind response: {corr_water}")
    # Aerodynamic Stokes drag (+airVel * driftTime) advects waterfall spray/mist downwind
    # along the +X/+Y wind vector toward both east-bank cameras (depth_delta_m <= -0.02 m
    # and 3D world-space centroid advancing along the measured GPU waterfall_gust wind vector).
    check(corr_spray["mean_rgb_diff"] >= 4.0 and corr_spray["changed_pixels"] > 20000 and
          corr_spray["downwind_mean_delta_m"] > 0.0 and corr_spray.get("depth_delta_m", 0.0) <= -0.02 and
          corr_spray_side["mean_rgb_diff"] >= 4.0 and corr_spray_side["changed_pixels"] > 15000 and
          corr_spray_side["downwind_mean_delta_m"] > 0.0 and corr_spray_side.get("depth_delta_m", 0.0) <= -0.02,
          f"Weak waterfall spray downwind drift: front={corr_spray} side={corr_spray_side}")
    check(corr_sheet["mean_rgb_diff"] >= 2.0, f"Weak waterfall sheet wind response: {corr_sheet}")

    # Temporal gust modulation: steady waterfall at gust tick 300 vs inter-gust trough tick 600.
    gust_grass = domain_diff(v_wind, v_trough, 5)
    gust_water = domain_diff(v_wind, v_trough, 2)
    gust_spray = domain_diff(v_wind, v_trough, 10)
    speed_trough = p_trough["open_luv"]["speed_m_s"]
    speed_gust = p_wind["open_luv"]["speed_m_s"]
    check(speed_gust > speed_trough * 1.15 and gust_grass["changed_pixels"] > 1000 and
          gust_water["changed_pixels"] > 1000 and gust_spray["changed_pixels"] > 1000,
          f"Temporal gust modulation failed: trough={speed_trough:.3f} gust={speed_gust:.3f}")

    # Boulder & cliff Luv vs Lee wind-shadow probes.
    o_luv = p_wind["open_luv"]
    b_lee = p_wind["boulder_lee"]
    b_aloft = p_wind["boulder_aloft"]
    m_lee = p_wind["meadow_boulder_lee"]
    c_lee = p_wind["canyon_lee"]

    check(o_luv["shelter"] >= 0.95 and b_lee["shelter"] <= 0.65 and b_aloft["shelter"] >= 0.95,
          f"Boulder Luv/Lee/Aloft shelter invalid: luv={o_luv} lee={b_lee} aloft={b_aloft}")
    check(b_lee["speed_m_s"] <= 0.65 * o_luv["speed_m_s"],
          f"Boulder Lee speed not attenuated vs Luv: luv={o_luv['speed_m_s']} lee={b_lee['speed_m_s']}")
    check(m_lee["shelter"] <= 0.72 and c_lee["shelter"] <= 0.65,
          f"Meadow/canyon Lee not sheltered: meadow={m_lee} canyon={c_lee}")

    # Shelter negative control: --no-wind-shelter restores shelter == 1.0 everywhere.
    for name, p in p_noshel.items():
        check(p["shelter"] >= 0.999, f"--no-wind-shelter left residual shelter at {name}: {p}")
    check(p_noshel["boulder_lee"]["speed_m_s"] >= b_lee["speed_m_s"] * 1.45,
          "--no-wind-shelter did not restore boulder Lee wind speed")
    check(p_noshel["meadow_boulder_lee"]["speed_m_s"] >= m_lee["speed_m_s"] * 1.30,
          "--no-wind-shelter did not restore meadow boulder Lee wind speed")

    # Rendered Showcase pixel diff between wind_shelter ON vs OFF.
    shelter_grass = domain_diff(v_wind, v_noshel, 5)
    shelter_water = domain_diff(v_wind, v_noshel, 2)
    shelter_spray = domain_diff(v_wind, v_noshel, 10)
    check(shelter_grass["changed_pixels"] > 200 and shelter_water["changed_pixels"] > 200 and
          shelter_spray["changed_pixels"] > 200,
          f"Wind-shadow did not change rendered Showcase grass/water/spray: grass={shelter_grass} water={shelter_water} spray={shelter_spray}")

    # 2. Robot landscape: terrain hill/ridge & boulder Lee-zone + organic 4K ground/path blending
    r_wind = load_json(out / "robot_wind/report.json")
    r_noshel = load_json(out / "robot_no_shelter/report.json")
    r_calm = load_json(out / "robot_calm/report.json")
    for rep in (r_wind, r_noshel, r_calm):
        safe_gpu(rep, True)

    rp_wind = probe_map(r_wind, ROBOT_PROBES)
    rp_noshel = probe_map(r_noshel, ROBOT_PROBES)
    rp_calm = probe_map(r_calm, ROBOT_PROBES)
    for name, p in rp_calm.items():
        check(p["speed_m_s"] == 0.0, f"Robot calm probe {name} non-zero: {p}")

    h_luv = rp_wind["hill_luv"]
    r_lee = rp_wind["ridge_lee"]
    r_aloft = rp_wind["ridge_aloft"]
    l_lee = rp_wind["lake_lee"]
    rk_luv = rp_wind["rock_luv"]
    rk_lee = rp_wind["rock_lee"]
    check(h_luv["shelter"] >= 0.95 and r_aloft["shelter"] >= 0.95 and
          r_lee["shelter"] <= 0.55 and l_lee["shelter"] <= 0.78,
          f"Terrain hill/ridge Lee-zone invalid: luv={h_luv} ridge_lee={r_lee} aloft={r_aloft} lake_lee={l_lee}")
    check(rk_luv["shelter"] >= 0.95 and rk_lee["shelter"] <= 0.78 and
          rk_lee["speed_m_s"] < rk_luv["speed_m_s"] * 0.70,
          f"Robot bank rock Lee-zone invalid: luv={rk_luv} lee={rk_lee}")
    for name, p in rp_noshel.items():
        check(p["shelter"] >= 0.999, f"Robot --no-wind-shelter residual at {name}: {p}")
    check(rp_noshel["lake_lee"]["speed_m_s"] > l_lee["speed_m_s"] * 1.25 and
          rp_noshel["rock_lee"]["speed_m_s"] > rk_lee["speed_m_s"] * 1.25,
          "Robot --no-wind-shelter did not restore Lee wind speeds")

    robot_shelter_grass = domain_diff(out / "robot_wind/view-0", out / "robot_no_shelter/view-0", 5)
    robot_shelter_water = domain_diff(out / "robot_wind/view-0", out / "robot_no_shelter/view-0", 2)
    check(robot_shelter_grass["changed_pixels"] > 200 and robot_shelter_water["changed_pixels"] > 100,
          f"Terrain hill Lee-zone had no visible grass/water response: {robot_shelter_grass} {robot_shelter_water}")

    path_smooth = path_border_smoothness(out / "robot_wind/view-1")
    check(path_smooth["median_albedo_step_rgb8"] < 18.0,
          f"Hard stamp edge detected at path border: {path_smooth}")

    # 3. 4K-Felsental triplanar & TerrainChunkMesh boundary proof
    v_tri = load_json(out / "valley_triplanar/report.json")
    v_notri = load_json(out / "valley_no_triplanar/report.json")
    safe_gpu(v_tri, True)
    safe_gpu(v_notri, True)
    check(v_tri["vram_peak_bytes"] <= 4 * 1024**3, "Valley VRAM cap exceeded")
    tri_pixels_on = sum(v["triplanar_rock_pixels"] for v in v_tri["views"])
    tri_pixels_off = sum(v["triplanar_rock_pixels"] for v in v_notri["views"])
    check(tri_pixels_on > 10000 and tri_pixels_off == 0,
          f"Triplanar toggle ineffective on valley: on={tri_pixels_on} off={tri_pixels_off}")
    valley_diff = domain_diff(out / "valley_triplanar/view-0", out / "valley_no_triplanar/view-0", 1)
    check(valley_diff["changed_pixels"] > 5000, f"Valley triplanar did not alter terrain: {valley_diff}")

    meta = load_json(out / "meta.json")
    check(isinstance(meta.get("binary_sha256"), str) and len(meta["binary_sha256"]) == 64,
          f"Missing binary_sha256 in {out / 'meta.json'}")
    if check_only:
        audit = load_json(out / "desktop.json")
        check(audit["new_wind_windows"] == 0 and audit["launcher_exit"] == 0
              and audit["before"] == 0 and audit["after"] == 0
              and audit["during_samples"] > 0 and audit["sources"]
              and audit["backend"] == "native",
              f"Missing clean native desktop window audit: {audit}")

    summary = {
        "schema": 1,
        "status": "PASS",
        "binary_sha256": meta["binary_sha256"],
        "showcase": {
            "vram_peak_mib": round(rep_wind["vram_peak_bytes"] / (1024**2), 2),
            "grass_valid": rep_wind["grass"]["valid"],
            "grass_drawn": rep_wind["grass"]["drawn"],
            "correlation_wind_vs_calm": {
                "grass": corr_grass,
                "water": corr_water,
                "spray_front": corr_spray,
                "spray_side": corr_spray_side,
                "sheet": corr_sheet,
            },
            "gust_modulation_tick300_vs_600": {
                "open_luv_speed_trough_m_s": speed_trough,
                "open_luv_speed_gust_m_s": speed_gust,
                "grass_changed_pixels": gust_grass["changed_pixels"],
                "water_changed_pixels": gust_water["changed_pixels"],
                "spray_changed_pixels": gust_spray["changed_pixels"],
            },
            "probes_wind": p_wind,
            "probes_no_shelter": p_noshel,
            "probes_calm": p_calm,
            "shelter_rendered_diff": {
                "grass": shelter_grass,
                "water": shelter_water,
                "spray": shelter_spray,
            },
        },
        "robot_hill_and_path": {
            "probes_wind": rp_wind,
            "probes_no_shelter": rp_noshel,
            "shelter_rendered_diff": {
                "grass": robot_shelter_grass,
                "water": robot_shelter_water,
            },
            "path_border_smoothness": path_smooth,
        },
        "valley_triplanar": {
            "vram_peak_mib": round(v_tri["vram_peak_bytes"] / (1024**2), 2),
            "triplanar_rock_pixels_on": tri_pixels_on,
            "triplanar_rock_pixels_off": tri_pixels_off,
            "terrain_changed_pixels": valley_diff["changed_pixels"],
        },
        "hashes": {
            "showcase_wind_rgb": sha(v_wind / "rgb.png"),
            "showcase_calm_rgb": sha(v_calm / "rgb.png"),
            "showcase_no_shelter_rgb": sha(v_noshel / "rgb.png"),
            "robot_wind_rgb": sha(out / "robot_wind/view-1/rgb.png"),
            "valley_triplanar_rgb": sha(out / "valley_triplanar/view-0/rgb.png"),
        },
    }
    summary_path = out / "summary.json"
    if check_only:
        check(summary_path.is_file(), f"Missing {summary_path}")
        check(load_json(summary_path) == summary, "summary.json does not match replayed evidence")
    else:
        save(summary_path, summary)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--check", action="store_true", help="Verify existing evidence offline without GPU")
    args = parser.parse_args()

    if not args.check:
        if args.out.exists():
            parser.error(f"Choose a fresh output directory: {args.out}")
        audit_native_tests(args.out)
        binary = args.bin / "rendercheck"
        collect(args.out, binary)

    summary = verify(args.out, check_only=args.check)
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
