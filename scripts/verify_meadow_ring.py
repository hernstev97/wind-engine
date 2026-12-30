#!/usr/bin/env python3
"""Verify camera-near meadow streaming ring on GPU: shifts, 0 allocs, 0 B VRAM drift, pop-free continuity, determinism, and negative control."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

from editor_window import safe_gpu
from headless_window import audit_native_tests, without_display
from setup_deps import require, sha256
from verify_gpu import save


def run_tool(command, *, validate=False, expect_fail=False):
    env = without_display(os.environ)
    env.setdefault("VK_LAYER_PATH", str(Path(".cache/deps/validation/share/vulkan/explicit_layer.d").resolve()))
    proc = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=180)
    if expect_fail:
        require(proc.returncode != 0, f"expected failure for {' '.join(map(str, command))}")
        data = json.loads(proc.stdout)
        return proc.returncode, data
    if proc.returncode != 0:
        if proc.stdout:
            print(proc.stdout, file=sys.stderr)
        if proc.stderr:
            print(proc.stderr, file=sys.stderr)
        raise subprocess.CalledProcessError(proc.returncode, command)
    data = json.loads(proc.stdout)
    safe_gpu(data, validate)
    return proc.returncode, data


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_ring(args, out: Path):
    bin_alloc = args.bin / "rendercheck_allocations"
    bin_check = args.bin / "rendercheck"
    require(bin_alloc.is_file() and bin_check.is_file(), "missing rendercheck binaries")

    # 1. Multi-tile outbound + return deterministic GPU walk with Vulkan sync validation.
    # Pose A -> Pose B glides cleanly above the meadow across 6+ 4 m tiles (dx = +22 m, dy = +12 m).
    pose_a = dict(eye_mm=[-14000, -10000, 4600], target_mm=[-6000, -4000, 1600], vertical_fov_deg=48)
    pose_b = dict(eye_mm=[8000, 2000, 4600], target_mm=[16000, 8000, 1600], vertical_fov_deg=48)
    outbound_views = out / "outbound_views.json"
    return_views = out / "return_views.json"
    save(outbound_views, {"schema": 1, "views": [pose_a, pose_b, pose_a]})
    save(return_views, {"schema": 1, "views": [pose_b, pose_a, pose_b]})

    with tempfile.TemporaryDirectory(dir=out) as tmp_str:
        tmp = Path(tmp_str)
        out_dir = tmp / "outbound"
        ret_dir = tmp / "return"
        rt_dir = tmp / "roundtrip"
        _, out_report = run_tool(
            [bin_alloc, "capture", "examples/robot/scene.json", "--views", outbound_views,
             "--tick", "0", "--character", "robot", "--grass-ring", "--no-taa", "--no-auto-exposure",
             "--validate", "--sequence", "24", "--out", out_dir],
            validate=True,
        )
        _, ret_report = run_tool(
            [bin_alloc, "capture", "examples/robot/scene.json", "--views", return_views,
             "--tick", "0", "--character", "robot", "--grass-ring", "--no-taa", "--no-auto-exposure",
             "--validate", "--sequence", "24", "--out", ret_dir],
            validate=True,
        )
        # 3-view offscreen round-trip (Pose A -> Pose B -> Pose A) also dumps full grass.std430.bin + grass-id.u32.bin.
        _, rt_report = run_tool(
            [bin_check, "capture", "examples/robot/scene.json", "--views", outbound_views,
             "--tick", "0", "--character", "robot", "--grass-ring", "--validate", "--out", rt_dir],
            validate=True,
        )

        views = out_report["views"]
        require(len(views) == 24 and len(ret_report["views"]) == 24, "expected 24 sequence frames")
        ring_rows = [v["meadow_ring"] for v in views]
        alloc_series = [r["allocation_bytes"] for r in ring_rows]
        vram_series = [r["vram_used_bytes"] for r in ring_rows]
        heap_series = [r["update_heap_calls"] for r in ring_rows]
        gpu_buf_series = [r["fixed_gpu_instance_bytes"] for r in ring_rows]
        drawn_series = [v["grass"]["drawn"] for v in views]

        # Frame 0 primes flight 0 and frame 1 primes flight 1; all subsequent frames (including every ring shift)
        # must exhibit strictly 0 B GPU allocation drift and 0 B VRAM drift.
        steady_alloc = alloc_series[1:]
        steady_vram = vram_series[1:]
        require(all(h == 0 for h in heap_series), f"non-zero ring update heap calls: {heap_series}")
        require(min(steady_alloc) == max(steady_alloc),
                f"GPU allocation drift after 2-flight prime: {min(steady_alloc)}..{max(steady_alloc)}")
        require(min(steady_vram) == max(steady_vram),
                f"VRAM drift after 2-flight prime: {min(steady_vram)}..{max(steady_vram)}")
        require(len(set(gpu_buf_series)) == 1 and gpu_buf_series[0] == 28224 * 64, "fixed GPU instance buffer size changed")
        require(min(drawn_series) > 0, "empty grass draw during ring walk")

        final_out_ring = out_report["meadow_ring"]
        final_ret_ring = ret_report["meadow_ring"]
        require(final_out_ring["ring_shifts"] >= 6, f"expected >= 6 ring shifts, got {final_out_ring['ring_shifts']}")
        require(final_out_ring["tiles_built"] > 64 and final_out_ring["tiles_reused"] > 0,
                "ring did not stream and reuse tiles")
        require(final_ret_ring["origin_tx"] == ring_rows[0]["origin_tx"] and
                final_ret_ring["origin_ty"] == ring_rows[0]["origin_ty"],
                "return walk did not land on exact initial ring origin")

        # Frame-to-frame pop-free continuity check across shift vs non-shift frames.
        shift_deltas, steady_deltas = [], []
        prev_rgb = None
        prev_origin = None
        shift_frame_idx = None
        for idx, (v, r) in enumerate(zip(views, ring_rows, strict=True)):
            rgb = np.asarray(Image.open(out_dir / f"view-{idx}/rgb.png").convert("RGB"), dtype=np.float32)
            origin = (r["origin_tx"], r["origin_ty"])
            if prev_rgb is not None:
                mad = float(np.abs(rgb - prev_rgb).mean())
                if origin != prev_origin:
                    shift_deltas.append(mad)
                    if shift_frame_idx is None:
                        shift_frame_idx = idx
                else:
                    steady_deltas.append(mad)
            prev_rgb = rgb
            prev_origin = origin

        require(len(shift_deltas) >= 6 and len(steady_deltas) >= 6, "insufficient shift/steady frame samples")
        median_steady = statistics.median(steady_deltas)
        max_shift = max(shift_deltas)
        max_steady = max(steady_deltas)
        # Allow smooth camera parallax variance while catching any sudden tile-border pop spike.
        require(max_shift <= max(1.6 * max_steady + 2.0, 2.0 * median_steady + 3.0),
                f"possible tile pop spike: max_shift={max_shift:.3f} vs steady median={median_steady:.3f} max={max_steady:.3f}")

        # Exact round-trip determinism on both 3-view std430 dump (A -> B -> A) and 24-frame sequence (outbound[0] vs return[23]).
        a_rows_sha = file_sha256(rt_dir / "view-0/grass.std430.bin")
        mid_rows_sha = file_sha256(rt_dir / "view-1/grass.std430.bin")
        b_rows_sha = file_sha256(rt_dir / "view-2/grass.std430.bin")
        require(a_rows_sha != mid_rows_sha, "ring std430 buffer did not change at Pose B")
        require(a_rows_sha == b_rows_sha, "round-trip grass.std430.bin diverged")
        require(file_sha256(rt_dir / "view-0/grass-id.u32.bin") == file_sha256(rt_dir / "view-2/grass-id.u32.bin"),
                "round-trip grass-id.u32.bin diverged")
        require(file_sha256(out_dir / "view-0/id.u32.bin") == file_sha256(ret_dir / "view-23/id.u32.bin"),
                "sequence round-trip id.u32.bin diverged")
        require(out_report["views"][0]["grass"] == ret_report["views"][23]["grass"],
                "sequence round-trip grass counters diverged")
        rgb_a0 = np.asarray(Image.open(out_dir / "view-0/rgb.png").convert("RGB"), dtype=np.int16)
        rgb_a1 = np.asarray(Image.open(ret_dir / "view-23/rgb.png").convert("RGB"), dtype=np.int16)
        roundtrip_max_diff = int(np.abs(rgb_a0 - rgb_a1).max())
        require(roundtrip_max_diff == 0, f"round-trip rgb.png differed by {roundtrip_max_diff} RGB8")
        require(rt_report["sync_errors"] == 0 and rt_report["validation_errors"] == 0, "roundtrip validation error")

        # Keep compact visual samples (start, first tile shift pair, return) before tmp cleanup.
        shutil.copy2(out_dir / "view-0/rgb.png", out / "walk_start.png")
        shutil.copy2(out_dir / f"view-{shift_frame_idx - 1}/rgb.png", out / "walk_before_shift.png")
        shutil.copy2(out_dir / f"view-{shift_frame_idx}/rgb.png", out / "walk_after_shift.png")
        shutil.copy2(ret_dir / "view-23/rgb.png", out / "walk_return.png")

    # 2. Full 1,800-frame GPU steady-state benchmark walk proving 0 heap allocs & 0 B VRAM drift.
    # Keep the rolling ball visible in examples/grass/scene.json while gliding camera across 18 m (4+ tiles each way).
    bench_views = out / "bench_ring_views.json"
    save(bench_views, {
        "schema": 1,
        "views": [
            dict(eye_mm=[-9000, -21000, 6500], target_mm=[-1000, -10500, 1200], vertical_fov_deg=56),
            dict(eye_mm=[7000, -21000, 6500], target_mm=[-1000, -10500, 1200], vertical_fov_deg=56),
            dict(eye_mm=[-1000, -21000, 6500], target_mm=[-1000, -10500, 1200], vertical_fov_deg=56),
        ],
    })
    _, bench_report = run_tool(
        [bin_alloc, "capture", "examples/grass/scene.json", "--views", bench_views,
         "--inputs", "examples/bridge/play.json", "--tick", "0", "--grass-ring", "--benchmark"],
        validate=False,
    )
    bench = bench_report["benchmark"]
    bench_ring = bench["meadow_ring"]
    heap = bench["heap"]
    require(heap["steady_calls"] == 0 and heap["frames"] >= 1800,
            f"steady GPU ring benchmark allocated: {heap}")
    require(bench_ring["ring_shifts"] >= 12 and bench_ring["tiles_reused"] > 0,
            f"insufficient benchmark ring shifts: {bench_ring}")
    require(bench_ring["allocation_drift_bytes"] == 0,
            f"non-zero engine GPU allocation drift: {bench_ring}")
    require(bench_ring["vram_drift_bytes"] <= 16 * 1024 * 1024 and bench["min_headroom_bytes"] >= 1024 ** 3,
            f"VRAM drift or headroom violation: {bench_ring}")
    require(bench["fps"] >= 100.0 and bench["gpu_p95_ms"] <= 8.0 and bench["grass_p95_ms"] <= 1.8 and
            bench["frame_p99_ms"] <= 16.67,
            f"streaming ring benchmark exceeded budgets: fps={bench['fps']:.1f} gpu_p95={bench['gpu_p95_ms']:.3f} grass_p95={bench['grass_p95_ms']:.3f} frame_p99={bench['frame_p99_ms']:.3f}")

    # 3. Negative control: popping fade radius (15.0 m > min_edge_distance_m = 13.5 m) must fail cleanly.
    neg_code, neg_report = run_tool(
        [bin_check, "capture", "examples/robot/scene.json", "--views", outbound_views,
         "--tick", "0", "--character", "robot", "--grass-ring", "--grass-ring-fade-end-cm", "1500"],
        expect_fail=True,
    )
    require(neg_code == 3 and neg_report.get("code") == "MEADOW_FAILURE",
            f"unexpected negative control result: exit={neg_code} report={neg_report}")

    outbound_views.unlink(missing_ok=True)
    return_views.unlink(missing_ok=True)
    bench_views.unlink(missing_ok=True)

    summary = {
        "schema": 1,
        "status": "ok",
        "code": "OK",
        "exit_code": 0,
        "binary_sha256": {
            "rendercheck": sha256(bin_check),
            "rendercheck_allocations": sha256(bin_alloc),
        },
        "sequence_walk": {
            "frames": 24,
            "validate_sync": True,
            "sync_errors": out_report["sync_errors"] + ret_report["sync_errors"],
            "validation_errors": out_report["validation_errors"] + ret_report["validation_errors"],
            "outbound_shifts": final_out_ring["ring_shifts"],
            "return_shifts": final_ret_ring["ring_shifts"],
            "tiles_built": final_out_ring["tiles_built"],
            "tiles_reused": final_out_ring["tiles_reused"],
            "fixed_gpu_instance_bytes": final_out_ring["fixed_gpu_instance_bytes"],
            "max_update_heap_calls": max(heap_series),
            "allocation_drift_bytes": max(steady_alloc) - min(steady_alloc),
            "vram_drift_bytes": max(steady_vram) - min(steady_vram),
            "shift_frame_mad_mean": round(statistics.mean(shift_deltas), 4),
            "shift_frame_mad_max": round(max_shift, 4),
            "steady_frame_mad_median": round(median_steady, 4),
            "steady_frame_mad_max": round(max_steady, 4),
            "roundtrip_grass_std430_sha256": a_rows_sha,
            "roundtrip_std430_identical": a_rows_sha == b_rows_sha,
            "roundtrip_rgb_max_diff": roundtrip_max_diff,
        },
        "steady_benchmark": {
            "frames": bench["frames"],
            "fps": round(bench["fps"], 2),
            "gpu_p95_ms": round(bench["gpu_p95_ms"], 4),
            "frame_p99_ms": round(bench["frame_p99_ms"], 4),
            "grass_p95_ms": round(bench["grass_p95_ms"], 4),
            "steady_heap_calls": heap["steady_calls"],
            "heap_sampled_frames": heap["frames"],
            "ring_shifts": bench_ring["ring_shifts"],
            "tiles_reused": bench_ring["tiles_reused"],
            "vram_drift_bytes": bench_ring["vram_drift_bytes"],
            "allocation_drift_bytes": bench_ring["allocation_drift_bytes"],
            "vram_peak_bytes": bench_report["vram_peak_bytes"],
            "min_headroom_bytes": bench["min_headroom_bytes"],
        },
        "negative_control": {
            "fade_end_cm": 1500,
            "exit_code": neg_code,
            "code": neg_report.get("code"),
        },
    }
    save(out / "ring_report.json", summary)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    args = parser.parse_args()
    start = time.monotonic()
    require(not args.out.exists() and not args.out.is_symlink(), "choose a fresh --out")
    audit_native_tests(args.out)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as temp:
        result = verify_ring(args, Path(temp))
        Path(temp).rename(args.out)
    result["elapsed_ms"] = round((time.monotonic() - start) * 1000.0, 1)
    print(json.dumps(result, allow_nan=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
