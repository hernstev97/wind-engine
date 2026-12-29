#!/usr/bin/env python3
"""Verify scan fidelity and live recovery before timing thirty fresh Vulkan captures."""
import argparse
from contextlib import contextmanager
import json
import math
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

from headless_window import isolate_window_tests, require_nested

from bench_capture import cold_starts, p95
from pbr_checks import SCENE, VIEWS, compare_reference, controls, fixed_lighting, motion, verify_views
from pbr_readback import dimmed_scene, gray_card, matches_scene
from verify_gpu import (AREA, ROOT, Proof, centroid, check, decode, live_metrics, read_plane,
                        response, save, sha)
from wind_doctor import gpu_lock
from window_probe import Window, record

PACK = Path(".cache/pbr")
SHADER = Path("engine/render_vk/shaders/composite.slang")
BADGE = np.s_[475:532, :325]
HERO = Path("view-0/rgb.png")
FIXED = ("--no-gi", "--no-fog", "--no-clouds", "--no-bloom", "--no-auto-exposure")


def wait_for_lock():
    # Preflight only. The native process still has to take its own nonblocking lock.
    for _ in range(60):
        try:
            with gpu_lock():
                return
        except BlockingIOError:
            time.sleep(.5)
    raise RuntimeError("GPU_BUSY after 30 seconds")


def replace(target, data):
    pending = target.with_suffix(".pending")
    pending.write_bytes(data)
    pending.replace(target)


def move(source, scene, rock, x):
    rock["position_mm"][0] = x
    replace(source, json.dumps(scene).encode())


def milliseconds(start):
    return (time.perf_counter_ns()-start)/1e6


class PBRProof(Proof):
    busy_retries = 60

    def __init__(self, binary_dir, output):
        super().__init__(binary_dir, output)
        self.binaries["wind_import"] = sha(self.bin / "wind_import")

    def capture(self, scene, folder, *args):
        report, ms = self.invoke("rendercheck", "capture", scene, *FIXED, "--views", VIEWS, "--out", folder, *args)
        check(report == json.loads((folder / "report.json").read_text()), "Disk and stdout disagree")
        fixed_lighting(report)
        return report, ms

    @contextmanager
    def watch(self, source, label, *extra, validate=True):
        wait_for_lock()
        command = [self.bin / "wind_editor", source, *FIXED, "--views", VIEWS, "--tick", "0", "--watch",
                   "--out", self.out / label, *extra]
        if validate:
            command.append("--validate")
        stderr = self.out / (label + ".stderr.txt")
        start = time.perf_counter_ns()
        with stderr.open("w") as log, subprocess.Popen(
                command, env=require_nested(self.env), stdout=subprocess.PIPE, stderr=log, text=True) as process:
            window = Window(process)
            try:
                yield window
            finally:
                window.close()
                try:
                    out, _ = process.communicate(timeout=10)
                except subprocess.TimeoutExpired:
                    process.terminate()
                    raise
                elapsed = milliseconds(start)
        report = response(subprocess.CompletedProcess(command, process.returncode, out, stderr.read_text()),
                          0, "OK")
        live_metrics(report, validated=validate)
        fixed_lighting(report)
        check(report == json.loads((self.out / label / "report.json").read_text()), "Editor log mismatch")
        self.events.append({"command": list(map(str, command)), "exit": process.returncode, "ms": elapsed,
                            "code": report["code"], "world_hash": report["world_hash"]})

    def feedback(self, reference):
        initial, _ = self.invoke("worldctl", "validate", SCENE)
        check(initial["world_hash"] == reference["world_hash"], "Wrong initial revision")
        source = self.out / "scene.json"
        source.write_bytes(SCENE.read_bytes())
        scene = json.loads(source.read_text())
        rock = next(item for item in scene["commands"] if item["id"] == "rock")
        identity = reference["object_ids"]["rock"]
        before = self.out / "before"
        original = decode(before / HERO)
        prior_ids = read_plane(before / "view-0", "id.u32.bin", "<u4")
        old_footprint = prior_ids == identity
        prior_files = verify_views(before, reference)
        with self.watch(source, "editor") as window:
            old = window.wait(lambda img: matches_scene(img, original)
                              and np.max(img[500:520, 20:220]) > 180)
            busy, busy_ms = self.invoke("rendercheck", "--out", self.out / "busy",
                                        expected=5, code="GPU_BUSY", timeout=2)
            check(busy_ms < 2000 and not busy["device"] and not (self.out / "busy").exists(),
                  "Second process did not fail fast")
            replace(source, b'{"schema":999}')
            rejected = window.wait(lambda img: matches_scene(img, old) and
                                   np.count_nonzero(img[BADGE] != old[BADGE]) > 200)
            # One monotonic interval starts before mutation, serialization and atomic publication.
            start = time.perf_counter_ns()
            move(source, scene, rock, -810)

            def moved(image):
                delta = np.any(original[155:355, 310:580] != image[155:355, 310:580], axis=2)
                return delta.sum() > 35000 and np.count_nonzero(image[BADGE] != old[BADGE]) > 100

            new = window.wait(moved)
            to_window = milliseconds(start)
        # Editor capture, teardown and lock release all count toward this second reading.
        after = self.out / "after"
        report, _ = self.capture(source, after, "--validate", "--tick", "0", "--verify-motion")
        rgb = decode(after / HERO)
        check(moved(rgb) and matches_scene(new, rgb), "Stale decoded rock image")
        to_png = milliseconds(start)
        live_metrics(report, validated=True)
        motion(report)
        for label, frame in (("before", old), ("rejected", rejected), ("after", new)):
            Image.fromarray(frame).save(self.out / f"window-{label}.png")
        editor = json.loads((self.out / "editor/report.json").read_text())
        check(editor["scene_reloads"] == editor["rejected_reloads"] == 1 and
              editor["presented_frames"] >= 3, "Missing watch events")
        final, _ = self.invoke("worldctl", "validate", source)
        check(initial["world_hash"] != final["world_hash"] == report["world_hash"] == editor["world_hash"],
              "Editor and CLI revisions differ")
        check(reference["object_ids"] == report["object_ids"] == editor["object_ids"], "Unstable object ID")
        check(np.array_equal(decode(self.out / "editor/view-0/window.png"), rgb), "Wrong swapchain pixels")
        for plane in ("depth.f32.bin", "id.u32.bin", "hdr.rgba16f.bin"):
            check(sha(self.out / "editor/view-0" / plane) == sha(after / "view-0" / plane),
                  "Window and capture buffers differ")
        ids = read_plane(after / "view-0", "id.u32.bin", "<u4")
        footprint = ids == identity
        for key in np.unique(prior_ids):
            if key not in (0, 1, identity):
                check(np.array_equal(prior_ids == key, ids == key), "A control object moved")
        old_center, new_center = centroid(old_footprint), centroid(footprint)
        changed = np.any(original != rgb, axis=2)
        affected = int(np.count_nonzero(changed & (old_footprint | footprint)))
        shift = math.dist(old_center, new_center)
        check(shift > 180 and affected > 80000 and np.count_nonzero(footprint ^ old_footprint) > 80000,
              "Rock edit not visible")
        data = {"e2e_change_to_window_ms": to_window, "e2e_change_to_png_ms": to_png,
                "gpu_busy_ms": busy_ms, "rock_id": identity, "displacement_px": shift,
                "changed_rock_pixels": affected, "changed_rgb_pixels": int(changed.sum()),
                "before": {"world_hash": initial["world_hash"], "views": prior_files,
                           "centroid": old_center, "x_mm": -30},
                "after": {"world_hash": final["world_hash"], "views": verify_views(after, report),
                          "centroid": new_center, "x_mm": rock["position_mm"][0]},
                "editor": {"world_hash": editor["world_hash"], "presented": editor["presented_frames"],
                           "accepted": editor["scene_reloads"], "rejected": editor["rejected_reloads"],
                           "window_sha256": sha(self.out / "window-after.png")}}
        save(self.out / "feedback.json", data)
        print(f"Rock moved {shift:.2f} px, {affected} affected pixels. Window {to_window:.2f} ms, "
              f"PNG {to_png:.2f} ms", flush=True)
        self.invoke("rendercheck", "--out", before, expected=2, code="OUTPUT_EXISTS")
        check(verify_views(before, reference) == prior_files, "Existing capture overwritten")

    def reject_import(self, source, mesh, code):
        prior = sha(mesh)
        report, _ = self.invoke("wind_import", source, mesh, expected=2, code=code)
        check(report["asset_id"] == "boulder_01" and "boulder_01" in
              (self.out / f"{code}.stderr.txt").read_text() and sha(mesh) == prior,
              "Import did not retain previous mesh or identify bad asset")

    def reject_capture(self, root, code, label):
        destination = self.out / "invalid-scan"
        result, _ = self.invoke("rendercheck", "capture", SCENE, "--asset-root", root, "--views",
                                VIEWS, "--tick", "0", "--validate", "--out", destination,
                                expected=2, code=code, label=label)
        check(not destination.exists() and "boulder_01" in (self.out / (label+".stderr.txt")).read_text()
              and result["validation_errors"] == result["sync_errors"] == 0,
              "Failed asset published a capture or reached invalid Vulkan state")

    def recovery(self):
        with tempfile.TemporaryDirectory(dir=".cache") as tmp:
            cache = Path(tmp).resolve().relative_to(Path.cwd())
            source = cache / "source"
            shutil.copytree(PACK / "source", source)
            shutil.copytree(PACK / "pack", cache / "pack", copy_function=os.link)
            mesh = cache / "retained.mesh"
            valid, _ = self.invoke("wind_import", source, mesh)
            check(valid["mesh_sha256"] == sha(mesh) == sha(PACK / "pack/rock.mesh"), "Stale mesh")
            save(self.out / "import.json", valid)
            license_file = source / "manifest.json"
            gltf = source / "boulder_01_4k.gltf"
            original, scan = license_file.read_bytes(), gltf.read_bytes()
            # Repin the malformed document in this throwaway importer test. This
            # distinguishes a real parser error from the separate SHA-256 gate.
            gltf.write_bytes(scan[:75])
            manifest = json.loads(original)
            entry = next(i for i in manifest["assets"][0]["files"] if i["path"] == gltf.name)
            entry.update(bytes=gltf.stat().st_size, sha256=sha(gltf))
            save(license_file, manifest)
            self.reject_import(source, mesh, "INVALID_GLTF")
            license_file.write_bytes(original)
            self.reject_import(source, mesh, "ASSET_HASH")
            self.reject_capture(cache, "ASSET_HASH", "BROKEN_SCAN")
            gltf.write_bytes(scan)
            license_file.unlink()
            self.reject_import(source, mesh, "LICENSE_REQUIRED")
            self.reject_capture(cache, "LICENSE_REQUIRED", "MISSING_LICENSE")
            license_file.write_bytes(original)
            package = cache / "pack/package.json"
            prior = package.read_bytes()
            forged = json.loads(prior)
            forged["maps"]["rock-color.rgba"] = "0"*64
            # Atomic replacement detaches the private hard link first.
            replace(package, json.dumps(forged).encode())
            self.reject_capture(cache, "ASSET_HASH", "TAMPERED_PACKAGE")
            replace(package, prior)
            self.window_recovery(cache, license_file, gltf)
            check(sha(mesh) == valid["mesh_sha256"], "Prior output damaged")
            save(self.out / "recovery.json", {"prior_mesh_sha256": valid["mesh_sha256"],
                                             "retained_mesh_sha256": sha(mesh),
                                             "manifest_sha256": sha(license_file), "gltf_sha256": sha(gltf)})

    def window_recovery(self, cache, license_file, gltf):
        original, scan, shader = license_file.read_bytes(), gltf.read_bytes(), SHADER.read_bytes()
        candidate = cache / "compose.slang"
        candidate.write_bytes(shader)
        before = decode(self.out / "before" / HERO)
        off = decode(self.out / "gtao-off" / HERO)
        with self.watch(SCENE, "recovery", "--asset-root", cache, "--watch-shader", candidate) as window:
            first = window.wait(lambda img: matches_scene(img, before) and
                                np.max(img[500:520, 20:220]) > 180, timeout=10)
            Image.fromarray(first).save(self.out / "recovery-start.png")

            def recovered(img):
                # ImGui hover state can vary in the toolbar. Compare the full scene
                # outside both overlays and the revision/error badge separately.
                return matches_scene(img, first) and np.array_equal(first[BADGE], img[BADGE])

            window.shortcut("g")
            disabled = window.wait(lambda img: matches_scene(img, off))
            Image.fromarray(disabled).save(self.out / "window-gtao-off.png")
            window.shortcut("g")
            window.wait(recovered)

            def reject(label, path, broken, good):
                if broken is None:
                    path.unlink()
                else:
                    replace(path, broken)
                held = window.wait(lambda img: matches_scene(img, first)
                                   and np.count_nonzero(img[BADGE] != first[BADGE]) > 200)
                Image.fromarray(held).save(self.out / f"held-{label}.png")
                replace(path, good)
                window.wait(recovered)

            reject("license", license_file, None, original)
            reject("gltf", gltf, scan[:75], scan)
            reject("syntax", candidate, shader + b"\nfloat broken = ;\n", shader)
            reject("layout", candidate, shader.replace(b"binding(19,0)", b"binding(31,0)"), shader)
            replace(candidate, shader.replace(b"agx(hdr)", b"agx(hdr * .5)"))
            edited = window.wait(lambda img: np.count_nonzero(img[AREA] != first[AREA]) > 250000
                                 and dimmed_scene(img, first))
            check(edited[AREA].mean() < first[AREA].mean() - 8, "Compatible shader did not run")
            Image.fromarray(edited).save(self.out / "shader-edited.png")
            replace(candidate, shader)
            restored = window.wait(recovered)
            Image.fromarray(restored).save(self.out / "shader-restored.png")
        result = json.loads((self.out / "recovery/report.json").read_text())
        check(result["shader_rejections"] == 2 and result["asset_rejections"] == 2 and
              result["shader_reloads"] == 5 and result["gtao"], "Invalid recovery counters")
        diagnostics = (self.out / "recovery.stderr.txt").read_text()
        for code in ("ASSET_HASH", "LICENSE_REQUIRED", "boulder_01", "SHADER_COMPILE",
                     "SHADER_LAYOUT", "error"):
            check(code in diagnostics, f"Missing diagnostic {code}")
        check(np.array_equal(before, decode(self.out / "recovery/view-0/window.png")),
              "Recovery damaged the swapchain")

    def reloads(self):
        source = self.out / "reload.json"
        source.write_bytes(SCENE.read_bytes())
        scene = json.loads(source.read_text())
        rock = next(item for item in scene["commands"] if item["id"] == "rock")
        original = decode(self.out / "before" / HERO)
        samples = []
        # The strip above the plane is free of shadows, spheres and editor UI.
        # Compare the skyline against the fixed sky on either side of the original scan.
        with self.watch(source, "reloads", validate=False) as window:
            previous = window.wait(lambda img: matches_scene(img, original))
            for i in range(30):
                left = i % 2 == 0
                x = (-810 - 6*i) if left else (750 + 6*i)

                def skyline(img):
                    band = np.any(img[83:139] != original[83:139], axis=2)
                    return band[:, :350], band[:, 610:]

                def seen(frame):
                    a, b = skyline(frame)
                    near, far = (a, b) if left else (b, a)
                    return (near.sum() > 200 and far.sum() == 0 and
                            np.count_nonzero(frame[BADGE] != previous[BADGE]) > 75)

                start = time.perf_counter_ns()
                move(source, scene, rock, x)
                frame = window.wait(seen)
                elapsed = milliseconds(start)
                a, b = skyline(frame)
                y, col = np.nonzero(a if left else b)
                state, _ = self.invoke("worldctl", "validate", source)
                npixels = len(y)
                samples.append({"x_mm": x, "ms": elapsed, "skyline_pixels": npixels,
                                "observed_px": [float(col.mean() + (0 if left else 610)), float(y.mean()+83)],
                                "world_hash": state["world_hash"]})
                Image.fromarray(frame).save(self.out / f"reload-{i+1:02}.png", compress_level=1)
                previous = frame
        report = json.loads((self.out / "reloads/report.json").read_text())
        usage = report["reload_vram_bytes"]
        check(report["world_hash"] == samples[-1]["world_hash"] and
              len({s["world_hash"] for s in samples}) == len(usage) == report["scene_reloads"] == 30
              and report["rejected_reloads"] == 0, "Incomplete reload series")
        check(all(0 < sample <= report["vram_peak_bytes"] for sample in usage), "Invalid VRAM history")
        medians = [statistics.median(usage[i:i+5]) for i in range(0, 30, 5)]
        drift = max(medians)-min(medians)
        duration = p95([s["ms"] for s in samples])
        save(self.out / "reloads.json", {"samples": samples, "nearest_rank_p95_ms": duration,
             "vram_bytes": usage, "median_groups": medians, "drift_bytes": drift,
             "peak_bytes": report["vram_peak_bytes"]})
        print(f"Rock reload P95 {duration:.2f} ms, VRAM median spread {drift} B", flush=True)
        if duration > 250 or drift > 64*1024**2 or all(a < b for a, b in zip(medians, medians[1:])):
            raise SystemExit(4)

    def verify(self, reference_dir, clip, benchmark):
        if clip:
            wait_for_lock()
            record(self.bin, self.out / "motion", self.env, SCENE, *FIXED, "--views", VIEWS)
            live_metrics(json.loads((self.out / "motion/window.json").read_text()), validated=True)
        self.negative()
        destination = self.out / "rejected-material"
        cap, _ = self.invoke("rendercheck", "capture", SCENE, "--views", VIEWS, "--validate",
                             "--max-vram-mb", "300", "--out", destination,
                             expected=4, code="VRAM_CAP", label="MATERIAL_CAP")
        check(not destination.exists() and cap["vram_cap_bytes"] == 300*1024**2 and
              cap["rejected_bytes"] + cap["vram_used_bytes"] > cap["vram_cap_bytes"] and
              cap["validation_errors"] == cap["sync_errors"] == 0, "Material cap did not fail cleanly")
        reference, _ = self.capture(SCENE, self.out / "before", "--tick", "0", "--validate",
                                    "--verify-motion")
        live_metrics(reference, validated=True)
        motion(reference)
        self.invoke("rendercheck", "capture", SCENE, "--views", VIEWS, "--no-motion", "--verify-motion",
                    "--out", self.out / "inactive", expected=3, code="INACTIVE_MOTION", label="FROZEN_SCAN")
        check(not (self.out / "inactive").exists(), "Published an inactive scan")
        self.feedback(reference)
        comparison = compare_reference(self.out / "before", reference_dir)
        save(self.out / "calibration.json", comparison)
        toggles = controls(self, reference)
        save(self.out / "controls.json", toggles)
        save(self.out / "card.json", gray_card(self.out, reference_dir))
        self.recovery()
        wait_for_lock()
        self.playback(*FIXED)
        draws = self.culling()
        save(self.out / "checks.json", {"binaries": self.binaries, "commands": self.events,
                                        "corner_visible_draws": draws, "reference": "pbr", "pbr_revision": 2})
        if benchmark:
            self.reloads()
            cold_starts(self, SCENE, VIEWS, verify_views, motion)
        check(self.binaries == {name: sha(self.bin / name) for name in self.binaries},
              "Binaries changed during verification")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--reference", type=Path, required=True, help="directory from render_reference.py")
    parser.add_argument("--clip", action="store_true")
    parser.add_argument("--benchmark", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    isolate_window_tests(args.out)
    proof = PBRProof(args.bin, args.out)
    try:
        proof.verify(args.reference, args.clip, args.benchmark)
    finally:
        save(proof.out / "commands.json", proof.events)
    print("Verified", args.out)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, TimeoutError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
