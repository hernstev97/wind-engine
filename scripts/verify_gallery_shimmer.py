#!/usr/bin/env python3
"""Verify temporal TAA shimmer stability across every non-editor gallery scene.

Pairs with `wind_eyes.py --shimmer-gate` (which tests the editor meadow world hash
`fnv1a64:59284b9d7202ccbd`) so all five gallery scenes and their distinct world
hashes have frozen, offline-recomputable 16-frame `--no-taa` vs TAA temporal
shimmer evidence:
  - `valley`     (`examples/valley/scene.json`, --valley --horizon --grass)
  - `underwater` (`examples/robot/scene.json`, --horizon --grass, bank/meadow view)
  - `showcase`   (`wind_editor --headless --scene showcase`, live wind + rapids + meadow)
  - `rapids`     (`wind_editor --headless --scene rapids`, live rapids control)
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

from editor_window import check, safe_gpu, save, sha
from headless_window import audit_native_tests, without_display
from wind_eyes import heatmap, plane, png, shimmer

SIZE = (960, 540)
FRAMES = 16


def slide_views(eye, target, fov, step_x_mm=1, count=FRAMES):
    return [
        {
            "eye_mm": [eye[0] + i * step_x_mm, eye[1], eye[2]],
            "target_mm": [target[0] + i * step_x_mm, target[1], target[2]],
            "vertical_fov_deg": fov,
        }
        for i in range(count)
    ]


RENDERCHECK_SCENES = {
    "valley": {
        "scene": "examples/valley/scene.json",
        "flags": ["--valley", "--horizon", "--grass", "--character", "robot"],
        "poses": slide_views([-3790, -9440, 3400], [-2470, 4430, 1950], 56),
        "min_grass_pixels": 10000,
        "min_shadow_pixels": 500,
    },
    "underwater": {
        "scene": "examples/robot/scene.json",
        "apply": "examples/water/submerged.json",
        "flags": ["--horizon", "--grass", "--character", "robot"],
        "poses": slide_views([-4200, -10800, 2400], [-1000, -200, 250], 46),
        "min_grass_pixels": 10000,
        "min_shadow_pixels": 500,
    },
}

EDITOR_SCENES = {
    "showcase": {
        "scene": "showcase",
        "min_grass_pixels": 10000,
        "max_ground_red": 0,
    },
    "rapids": {
        "scene": "rapids",
        "min_grass_pixels": 0,
        "max_ground_red": 0,
    },
}


def run_json(command, validate=True, timeout=240):
    env = without_display(os.environ)
    env.setdefault("VK_LAYER_PATH", str(Path(".cache/deps/validation/share/vulkan/explicit_layer.d").resolve()))
    proc = subprocess.run(
        [str(c) for c in command],
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(map(str, command))}\n{proc.stderr}")
    lines = [line for line in proc.stdout.splitlines() if line.strip().startswith("{")]
    check(bool(lines), f"Missing JSON report from {command[0]}")
    report = json.loads(lines[-1])
    safe_gpu(report, validate)
    check(report.get("sync_errors", 0) == 0 and report.get("validation_errors", 0) == 0,
          f"Validation/sync error in {command[0]}: {report.get('validation_message_id', '')}")
    return report


def editor_script(path):
    events = [{"event": "wait", "frames": 4}]
    for i in range(FRAMES):
        events.append({"event": "capture", "capture": f"f{i:02d}"})
        if i + 1 < FRAMES:
            events.append({"event": "wait", "frames": 1})
    save(path, {"schema": 1, "planes": True, "events": events})


def shadow_edge_mask(ids, shadow_path):
    ground = ids == 1
    if not shadow_path.exists():
        return None
    shadow = np.asarray(png(shadow_path))[:, :, 0].astype(np.int16)
    edge = np.zeros_like(ground)
    edge[1:] = ground[1:] & ground[:-1] & (np.abs(np.diff(shadow, axis=0)) >= 12)
    return edge


def score_frames(frames, ids, edge):
    score, stats = shimmer(frames)
    red = score >= 8.0
    grass = ids == 5
    ground = ids == 1
    reactive_mask = (ids == 7) | (ids == 9) | (ids == 10)
    near_reactive = np.logical_or.reduce([
        np.roll(reactive_mask, (dy, dx), axis=(0, 1))
        for dy in range(-2, 3) for dx in range(-2, 3)
    ])
    terrain_and_grass = grass | ground | (ids == 7)
    stats.update(
        red=int(red.sum()),
        static_red=int(red[terrain_and_grass].sum()),
        grass_red=int(red[grass].sum()),
        grass_red_non_reactive=int(red[grass & ~near_reactive].sum()),
        ground_red=int(red[ground].sum()),
        ground_red_non_reactive=int(red[ground & ~near_reactive].sum()),
        grass_pixels=int(grass.sum()),
        ground_pixels=int(ground.sum()),
    )
    if edge is not None:
        stats.update(
            shadow_red=int(red[edge].sum()),
            shadow_mean=float(score[edge].mean()) if edge.any() else 0.0,
            shadow_pixels=int(edge.sum()),
        )
    else:
        stats.update(
            shadow_red=int(red[ground].sum()),
            shadow_mean=float(score[ground].mean()) if ground.any() else 0.0,
            shadow_pixels=int(ground.sum()),
        )
    return score, stats


def collect_rendercheck(name, spec, bin_dir, out_dir, validate):
    scene_dir = out_dir / name
    scene_dir.mkdir(parents=True)
    views_path = scene_dir / "views.json"
    poses = spec["poses"]
    save(views_path, {"schema": 1, "views": [poses[0], poses[-1], poses[0]]})

    results = {}
    control_hash = None
    ref_ids = None
    ref_edge = None

    with tempfile.TemporaryDirectory(dir=scene_dir) as tmp:
        tmp_path = Path(tmp)
        scene_path = Path(spec["scene"])
        if "apply" in spec:
            scene_path = tmp_path / "scene.json"
            shutil.copy2(spec["scene"], scene_path)
            proc = subprocess.run(
                [str(bin_dir / "worldctl"), "apply", str(scene_path), spec["apply"]],
                capture_output=True, text=True, check=False,
            )
            if proc.returncode != 0:
                raise RuntimeError(f"worldctl apply failed: {proc.stderr}")
        for taa, label in ((False, "before"), (True, "after")):
            raw_dir = tmp_path / label
            cmd = [
                bin_dir / "rendercheck", "capture", scene_path,
                "--views", views_path, "--tick", "0", "--sequence", str(FRAMES),
                *spec["flags"], "--out", raw_dir,
            ]
            if not taa:
                cmd.append("--no-taa")
            if validate:
                cmd.append("--validate")
            report = run_json(cmd, validate=validate)
            check(report["taa"] == taa and report["taa_frames"] == (FRAMES - 1 if taa else 0)
                  and len(report["views"]) == FRAMES, f"{name}/{label}: missing temporal sequence")

            if control_hash is None:
                control_hash = report["world_hash"]
            else:
                check(report["world_hash"] == control_hash, f"{name}: world_hash mismatch")

            mode_dir = scene_dir / label
            mode_dir.mkdir()
            frames = []
            for i in range(FRAMES):
                src_rgb = raw_dir / f"view-{i}" / "rgb.png"
                dst_rgb = mode_dir / f"frame-{i:02d}.png"
                shutil.copy2(src_rgb, dst_rgb)
                frames.append(np.asarray(png(dst_rgb, SIZE)))
            check(all(np.any(a != b) for a, b in zip(frames, frames[1:])), f"{name}/{label}: stale sequence")

            first = raw_dir / "view-0"
            ids = plane(first / "id.u32.bin", (SIZE[1], SIZE[0]), "<u4")
            if ref_ids is None:
                ref_ids = ids
                shutil.copy2(first / "id.u32.bin", scene_dir / "id.u32.bin")
                shutil.copy2(first / "shadow.png", scene_dir / "shadow.png")
                ref_edge = shadow_edge_mask(ref_ids, scene_dir / "shadow.png")
                check(int((ref_ids == 5).sum()) >= spec["min_grass_pixels"],
                      f"{name}: insufficient grass pixels ({int((ref_ids == 5).sum())})")
                check(ref_edge is not None and int(ref_edge.sum()) >= spec["min_shadow_pixels"],
                      f"{name}: insufficient shadow edge pixels")
            else:
                check(np.array_equal(ids, ref_ids), f"{name}: mismatched reset id plane")

            score, stats = score_frames(frames, ref_ids, ref_edge)
            heatmap(score, stats).save(mode_dir / "shimmer_map.png")
            save(mode_dir / "shimmer.json", stats)
            results[label] = stats

    b, a = results["before"], results["after"]
    passed = (
        b["grass_red"] >= 500
        and a["grass_red"] <= min(16, 0.05 * b["grass_red"])
        and a["shadow_red"] <= min(4, 0.10 * b["shadow_red"])
        and a["shadow_mean"] <= 0.70 * b["shadow_mean"]
        and a["grass_pixels"] >= spec["min_grass_pixels"]
        and a["shadow_pixels"] >= spec["min_shadow_pixels"]
        and a["mean_rgb8"] < b["mean_rgb8"]
    )
    return {
        "mode": "rendercheck_slide",
        "scene": spec["scene"],
        "world_hash": control_hash,
        "shadow_mask": "shadow_png_edges",
        "before": results["before"],
        "after": results["after"],
        "passed": passed,
    }


def collect_editor(name, spec, bin_dir, out_dir, validate):
    scene_dir = out_dir / name
    scene_dir.mkdir(parents=True)
    script_path = scene_dir / "script.json"
    editor_script(script_path)

    results = {}
    control_hash = None
    ref_ids = None

    with tempfile.TemporaryDirectory(dir=scene_dir) as tmp:
        tmp_path = Path(tmp)
        for taa, label in ((False, "before"), (True, "after")):
            raw_dir = tmp_path / label
            cmd = [
                bin_dir / "wind_editor", "--headless", "--scene", spec["scene"],
                "--height", str(SIZE[1]), "--script", script_path, "--out", raw_dir,
            ]
            if not taa:
                cmd.append("--no-taa")
            if validate:
                cmd.append("--validate")
            report = run_json(cmd, validate=validate, timeout=240)
            check(report["taa"] == taa, f"{name}/{label}: unexpected taa flag")
            f0_report = json.loads((raw_dir / "f00" / "report.json").read_text())
            if control_hash is None:
                control_hash = f0_report["world_hash"]
            else:
                check(f0_report["world_hash"] == control_hash, f"{name}: world_hash mismatch")

            mode_dir = scene_dir / label
            mode_dir.mkdir()
            frames = []
            for i in range(FRAMES):
                src_rgb = raw_dir / f"f{i:02d}" / "scene.png"
                dst_rgb = mode_dir / f"frame-{i:02d}.png"
                shutil.copy2(src_rgb, dst_rgb)
                frames.append(np.asarray(png(dst_rgb, SIZE)))
            check(all(np.any(a != b) for a, b in zip(frames, frames[1:])), f"{name}/{label}: stale sequence")

            ids = plane(raw_dir / "f00" / "id.u32.bin", (SIZE[1], SIZE[0]), "<u4")
            if ref_ids is None:
                ref_ids = ids
                shutil.copy2(raw_dir / "f00" / "id.u32.bin", scene_dir / "id.u32.bin")
                check(int((ref_ids == 5).sum()) >= spec["min_grass_pixels"],
                      f"{name}: insufficient grass pixels ({int((ref_ids == 5).sum())})")

            score, stats = score_frames(frames, ref_ids, None)
            heatmap(score, stats).save(mode_dir / "shimmer_map.png")
            save(mode_dir / "shimmer.json", stats)
            results[label] = stats

    b, a = results["before"], results["after"]
    if spec["min_grass_pixels"] > 0:
        passed = (
            b["grass_red"] >= 100
            and a["grass_red"] <= 0.25 * b["grass_red"]
            and a["grass_red_non_reactive"] <= 25
            and a["ground_red"] <= 0.50 * b["ground_red"]
            and a["grass_pixels"] >= spec["min_grass_pixels"]
        )
    else:
        passed = (
            a["grass_red"] == 0
            and a["ground_red"] == 0
            and a["shadow_red"] == 0
        )
    return {
        "mode": "wind_editor_headless",
        "scene": spec["scene"],
        "world_hash": control_hash,
        "shadow_mask": "all_ground_id1",
        "before": results["before"],
        "after": results["after"],
        "passed": passed,
    }


def verify_offline(root):
    summary = json.loads((root / "gallery_shimmer.json").read_text())
    audit = json.loads((root / "desktop.json").read_text())
    check(audit["new_wind_windows"] == audit["launcher_exit"] == 0
          and audit["during_samples"] and audit["sources"] and audit["backend"] == "native",
          "Missing clean native desktop window audit")
    expected_scenes = (*RENDERCHECK_SCENES.keys(), *EDITOR_SCENES.keys())
    check(set(summary["scenes"].keys()) == set(expected_scenes), "Incomplete gallery shimmer scene set")
    hashes = set()
    for name in expected_scenes:
        entry = summary["scenes"][name]
        hashes.add(entry["world_hash"])
        scene_dir = root / name
        ids = plane(scene_dir / "id.u32.bin", (SIZE[1], SIZE[0]), "<u4")
        shadow_path = scene_dir / "shadow.png"
        edge = shadow_edge_mask(ids, shadow_path) if shadow_path.exists() else None
        for label in ("before", "after"):
            mode_dir = scene_dir / label
            frames = [np.asarray(png(mode_dir / f"frame-{i:02d}.png", SIZE)) for i in range(FRAMES)]
            _, recomputed = score_frames(frames, ids, edge)
            check(json.loads(json.dumps(recomputed)) == entry[label],
                  f"Offline recomputation mismatch for {name}/{label}")
        check(entry["passed"], f"Scene failed shimmer gate: {name}")
        b, a = entry["before"], entry["after"]
        if entry["mode"] == "rendercheck_slide":
            check(a["grass_red"] <= min(16, 0.05 * b["grass_red"]) and
                  a["shadow_red"] <= min(4, 0.10 * b["shadow_red"]),
                  f"Rendercheck shimmer regression in {name}")
        elif entry["after"]["grass_pixels"] > 0:
            check(a["grass_red"] <= 0.25 * b["grass_red"] and a["grass_red_non_reactive"] <= 25,
                  f"Editor showcase shimmer regression in {name}")
        else:
            check(a["grass_red"] == 0 and a["shadow_red"] == 0,
                  f"Non-zero red shimmer in {name}")
    check(len(hashes) == len(expected_scenes), f"Duplicate world hashes across gallery scenes: {hashes}")
    check(summary["passed"], "gallery_shimmer.json passed != true")
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--out", type=Path, help="fresh output directory under runs/")
    mode.add_argument("--check", type=Path, help="verify frozen gallery shimmer output offline")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--no-validate", action="store_true", help="skip Vulkan validation layers")
    args = parser.parse_args()

    if args.check:
        summary = verify_offline(args.check)
        print("PASS", args.check, json.dumps({k: v["after"]["grass_red"] for k, v in summary["scenes"].items()}))
        return 0

    if args.out.exists() or args.out.is_symlink():
        parser.error("Choose a fresh --out directory")
    audit_native_tests(args.out)
    start = time.monotonic()
    validate = not args.no_validate
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        stage = Path(tmp)
        scenes = {}
        for name, spec in RENDERCHECK_SCENES.items():
            print(f"[gallery_shimmer] collecting {name} ...", flush=True)
            scenes[name] = collect_rendercheck(name, spec, args.bin, stage, validate)
        for name, spec in EDITOR_SCENES.items():
            print(f"[gallery_shimmer] collecting {name} ...", flush=True)
            scenes[name] = collect_editor(name, spec, args.bin, stage, validate)
        hashes = {v["world_hash"] for v in scenes.values()}
        passed = all(v["passed"] for v in scenes.values()) and len(hashes) == len(scenes)
        summary = {
            "schema": 1,
            "frames": FRAMES,
            "size": list(SIZE),
            "validate": validate,
            "binaries": {
                "rendercheck": sha(args.bin / "rendercheck"),
                "wind_editor": sha(args.bin / "wind_editor"),
            },
            "scenes": scenes,
            "distinct_world_hashes": len(hashes),
            "passed": passed,
            "elapsed_ms": round((time.monotonic() - start) * 1000.0, 1),
        }
        save(stage / "gallery_shimmer.json", summary)
        stage.rename(args.out)

    print(json.dumps({
        "status": "ok" if summary["passed"] else "fail",
        "passed": summary["passed"],
        "scenes": {
            k: {
                "world_hash": v["world_hash"],
                "grass_px": v["after"]["grass_pixels"],
                "before_grass_red": v["before"]["grass_red"],
                "after_grass_red": v["after"]["grass_red"],
                "before_shadow_red": v["before"]["shadow_red"],
                "after_shadow_red": v["after"]["shadow_red"],
                "passed": v["passed"],
            }
            for k, v in summary["scenes"].items()
        },
    }, indent=2))
    return 0 if summary["passed"] else 3


if __name__ == "__main__":
    sys.exit(main())
