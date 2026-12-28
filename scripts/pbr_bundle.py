"""Outdoor extension of the shared acceptance format. Everything here stays local."""
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

import numpy as np
from PIL import Image

from pbr_readback import dimmed_scene, gray_card, matches_scene
from setup_deps import ROOT, require, sha256

PRESETS = ("cpu-only", "debug-asan", "debug-tsan", "release")
PASSES = ("albedo.png", "roughness.png", "normal.png", "shadow.png", "gtao.png", "lighting.png",
          "depth.png", "id.png", "hdr.rgba16f.bin")
TOGGLES = ("gtao-off", "shadows-off", "agx-off", "normal-maps-off", "specular-off", "sky-off",
           "sun-21", "sun-18", "sun-15", "sun-10")


def read(path):
    return json.loads(path.read_text())


def save(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")


def appearance(path):
    # Descriptive display-space statistics only. Scene content and time of
    # day differ between the comparison photos and the matched path trace.
    with Image.open(path) as image:
        rgb = np.asarray(image.convert("RGB"), np.float32)/255
    luma = rgb @ np.array([.2126, .7152, .0722], dtype=np.float32)
    peak = rgb.max(2)
    saturation = np.ptp(rgb, axis=2)/np.maximum(peak, .001)
    return {"size": list(image.size), "luma_p05_p50_p95": np.percentile(luma, [5, 50, 95]).tolist(),
            "median_hsv_saturation": float(np.median(saturation)),
            "mean_red_minus_blue": float((rgb[:, :, 0]-rgb[:, :, 2]).mean()),
            "under_5pct_luma": float((luma < .05).mean()), "over_95pct_luma": float((luma > .95).mean())}


def collect(root, reference, look):
    qa = root / "qa"
    qa.mkdir()
    events = []

    def run(label, *args):
        path = qa / (label + ".log")
        print(label, flush=True, file=sys.stderr)
        start = time.perf_counter_ns()
        with path.open("xb") as log:
            proc = subprocess.run(args, stdout=log, stderr=subprocess.STDOUT, check=False)
        events.append({"command": list(map(str, args)), "log": path.name, "exit": proc.returncode,
                       "ms": (time.perf_counter_ns()-start)/1e6})
        save(qa / "commands.json", events)
        if proc.returncode:
            print(path.read_text(errors="replace")[-2000:], file=sys.stderr)
            proc.check_returncode()

    py = [sys.executable, "-B"]
    run("dependencies", *py, "scripts/setup_deps.py", "--verify-only")
    run("assets", *py, "scripts/setup_pbr.py", "--verify-only")
    shutil.copyfile(".cache/pbr/pack/package.json", qa / "package.json")
    shutil.copyfile("assets/pbr/manifest.json", qa / "manifest.json")
    for preset in PRESETS:
        run("configure-" + preset, "cmake", "--preset", preset)
        run("build-" + preset, "cmake", "--build", "--preset", preset, "-j", "10")
        run("test-" + preset, "ctest", "--preset", preset, "-j", "4", "-V")
        commands = read(Path("build") / preset / "compile_commands.json")
        flags = next(c["command"] for c in commands if c["file"].endswith("/terrain.cpp")
                     and "world_core" in c["file"])
        (qa / (preset + ".flags")).write_text(flags + "\n")
    for target in ("format-check", "tidy"):
        run(target, "cmake", "--build", "--preset", "release", "--target", target)
    run("shader-tools", "spirv-cross", "--revision")
    reflections = qa / "reflection"
    reflections.mkdir()
    for path in Path("build/release/engine/render_vk/shaders").glob("*.json"):
        shutil.copyfile(path, reflections / path.name)
        shutil.copyfile(path.with_suffix(".spv"), reflections / path.with_suffix(".spv").name)
    require(all(sha256(p) == sha256(Path("build/release/bin") / p.name) for p in (root / "bin").iterdir()),
            "release binaries changed after copy")
    # Keep the CPU target made before the measured run with its exact inputs and EXR.
    if reference is None:
        run("cycles", *py, "scripts/render_reference.py", "--out", root / "reference", "--samples", "512")
    else:
        require(reference.resolve().is_relative_to(ROOT / "runs"), "expected a local reference under runs")
        (root / "reference").mkdir()
        for name in ("run.json", "cycles.json", "cycles.png", "linear.exr", "cycles-rear.png",
                     "linear-rear.exr", "inputs.json", "cycles.log"):
            require(not (reference / name).is_symlink(), "unsafe reference")
            shutil.copyfile(reference / name, root / "reference" / name)
    if look:
        require(look.resolve().is_relative_to(ROOT / "runs"), "prepare local references under runs")
        (root / "look").mkdir()
        stills = sorted(look.iterdir())
        require(1 <= len(stills) <= 8, "expected one to eight local stills")
        for index, src in enumerate(stills, 1):
            require(src.is_file() and not src.is_symlink() and src.suffix.lower() in (".png", ".jpg"),
                    "only regular local stills are supported")
            target = root / "look" / f"ref-{index}{src.suffix.lower()}"
            shutil.copyfile(src, target)
            require(sha256(src) == sha256(target), "reference copy mismatch")

    from verify_pbr import wait_for_lock
    wait_for_lock()
    run("doctor", *py, "scripts/wind_doctor.py")
    wait_for_lock()
    run("legacy", *py, "scripts/verify_gpu.py", "--bin", root / "bin", "--out", root / "legacy")
    run("pbr", *py, "scripts/verify_pbr.py", "--bin", root / "bin", "--out", root / "proof",
        "--reference", root / "reference", "--benchmark", "--clip")
    images = [root / "proof/before/view-0/rgb.png", root / "reference/cycles.png"]
    if look:
        images.extend(sorted((root / "look").iterdir()))
    save(qa / "appearance.json", {p.relative_to(root).as_posix(): appearance(p) for p in images})


def verify(root, files, metrics):
    proof, qa = root / "proof", root / "qa"
    require(metrics["capture_p95_ms"] < 2000 and metrics["reload_p95_ms"] <= 250 and
            metrics["rebuild_p95_ms"] < 3000, "PBR timing budget exceeded")
    ctests = {}
    for preset in PRESETS:
        text = (qa / f"test-{preset}.log").read_text()
        match = re.search(r"100% tests passed(?:, 0 tests failed)? out of (\d+)", text)
        require(match and "Not Run" not in text and "Skipped" not in text and
                (preset == "cpu-only" or "assets.scan" in text), f"incomplete {preset} tests")
        ctests[preset] = int(match[1])
    for name, flag in (("debug-asan", "address,undefined"), ("debug-tsan", "thread")):
        require("-fsanitize=" + flag in (qa / f"{name}.flags").read_text(), "sanitizer flag missing")
    require(all(cmd["exit"] == 0 and ("qa/" + cmd["log"]) in files for cmd in read(qa / "commands.json")),
            "failed acceptance command")
    require("wind_doctor PASS OK" in (qa / "doctor.log").read_text() and
            "SYNC-HAZARD-WRITE-AFTER-WRITE" in (qa / "doctor.log").read_text(), "missing doctor proof")
    require("0 failed" in (qa / "tidy.log").read_text(), "missing clang-tidy result")
    checks = read(proof / "checks.json")
    require(checks["binaries"]["wind_import"] == files["bin/wind_import"],
            "stale importer")
    package, imported = read(qa / "package.json"), read(proof / "import.json")
    recovery = read(proof / "recovery.json")
    require(package["manifest_sha256"] == files["qa/manifest.json"] == imported["manifest_sha256"]
            and imported["mesh_sha256"] == package["mesh_sha256"] == recovery["retained_mesh_sha256"]
            == recovery["prior_mesh_sha256"] and len(package["maps"]) == 4 and package["mips"] == 13
            and package["resolution"] == 4096 and imported["validated_corners"] == 198366
            and imported["axes"] == "x,-z,y" and imported["material_slot"] == 0, "invalid asset proof")
    for name in ("INVALID_GLTF", "LICENSE_REQUIRED", "ASSET_HASH"):
        result = read(proof / f"{name}.json")
        require(result["code"] == name and result["asset_id"] == "boulder_01" and result["exit_code"] == 2
                and "boulder_01" in (proof / f"{name}.stderr.txt").read_text(), "wrong import rejection")
    for label, code in (("BROKEN_SCAN", "ASSET_HASH"), ("MISSING_LICENSE", "LICENSE_REQUIRED"),
                        ("TAMPERED_PACKAGE", "ASSET_HASH")):
        result = read(proof / f"{label}.json")
        require(result["code"] == code and result["exit_code"] == 2 and
                "boulder_01" in (proof / f"{label}.stderr.txt").read_text() and
                result["validation_errors"] == result["sync_errors"] == 0, "wrong startup rejection")
    cap = read(proof / "MATERIAL_CAP.json")
    require(cap["code"] == "VRAM_CAP" and cap["exit_code"] == 4 and
            cap["rejected_bytes"] + cap["vram_used_bytes"] > cap["vram_cap_bytes"] == 300*1024**2,
            "missing material cap rejection")
    require("qa/reflection/composeMain.json" in files and "qa/reflection/composeMain.spv" in files,
            "missing shader reflection")
    trace = read(root / "reference/run.json")
    require(trace["exit"] == 0 and all(files[f"reference/{name}"] == digest
            for name, digest in trace["outputs_sha256"].items()), "Cycles output mismatch")
    cycles = read(root / "reference/cycles.json")
    require(cycles["device"] == "CPU" and cycles["engine"] == "CYCLES" and cycles["samples"] >= 128 and
            cycles["view_transform"] == "AgX" and not cycles["gpu_device_nodes"], "wrong Cycles target")
    require(read(proof / "calibration.json")["cycles_sha256"] == files["reference/cycles.png"],
            "unmatched calibration target")
    # Older, single-camera snapshots must remain readable for --compare.
    revision = checks.get("pbr_revision", 1)
    require(revision in (1, 2), "unknown PBR proof revision")
    if revision == 2:
        require("rear_camera" in cycles and "proof/card.json" in files and
                all(name in trace["outputs_sha256"] for name in ("cycles-rear.png", "linear-rear.exr")),
                "missing two-sided calibration")
        require(read(proof / "card.json") == gray_card(proof, root / "reference"),
                "inconsistent two-sided calibration")
        for frame, capture in (("window-before", "before"), ("window-rejected", "before"),
                               ("window-after", "after"), ("window-gtao-off", "gtao-off"),
                               ("recovery-start", "before")):
            with Image.open(proof / (frame + ".png")) as actual, \
                    Image.open(proof / capture / "view-0/rgb.png") as expected:
                require(matches_scene(np.asarray(actual), np.asarray(expected)), "partial client update: " + frame)
    else:
        require("rear_camera" not in cycles and "proof/card.json" not in files, "inconsistent PBR revision")
    require(files["proof/before/view-0/rgb.png"] == files["proof/recovery/view-0/window.png"],
            "active pipeline did not recover")
    # Compare the sky above the UI as well as the scene below it. A mapped
    # client can still have black rows during the desktop's opening animation.
    with Image.open(proof / "before/view-0/rgb.png") as original:
        sky = np.asarray(original)[:12]
    for frame in ("window-before", "window-rejected", "window-after", "window-gtao-off",
                  *(f"reload-{i:02}" for i in range(1, 31))):
        with Image.open(proof / (frame + ".png")) as candidate:
            require(np.array_equal(sky, np.asarray(candidate)[:12]), "incomplete client: " + frame)
    valid = read(proof / "recovery/report.json")
    require(valid["shader_rejections"] == 2 and valid["shader_reloads"] == 5 and
            valid["asset_rejections"] == 2, "missing live failure")
    with Image.open(proof / "recovery-start.png") as original:
        start = np.asarray(original)
        for name in ("held-syntax", "held-layout", "held-gltf", "held-license", "shader-restored",
                     "shader-edited"):
            with Image.open(proof / (name+".png")) as candidate:
                frame = np.asarray(candidate)
                changed = np.count_nonzero(start[70:460] != frame[70:460])
                require(changed > 250000 if name == "shader-edited" else changed == 0,
                        "failed live recovery: " + name)
                if revision == 2:
                    check = dimmed_scene if name == "shader-edited" else matches_scene
                    require(check(frame, start), "partial client update: " + name)
    for name in ("before", "after", "editor", "recovery", *TOGGLES):
        report = read(proof / name / "report.json")
        require(report["validate_sync"] and report["validation_errors"] == report["sync_errors"] ==
                report["validation_warnings"] == 0 and report["scan"], f"unvalidated {name}")
        for i, view in enumerate(report["views"]):
            require(all(f"proof/{name}/view-{i}/{item}" in files for item in PASSES),
                    f"missing {name} attachment")
            if name in ("before", "after"):
                require(min(view[key] for key in ("gtao_pixels", "mapped_normal_pixels", "shadow_pixels",
                        "hdr_highlight_pixels")) > 100, "inactive effect")
    controls = read(proof / "controls.json")
    require(all(len(controls[name]) == 3 and all(c["changed_rgb_pixels"] > 1000 for c in controls[name])
                for name in TOGGLES), "missing toggle response")
    require(all(not c["sky_pixels_changed"] and min(c[mask]["darker_by_4_or_more"] for mask in
                ("ground_within_10px", "rock_cavities")) > 500 for c in controls["gtao-off"]),
            "missing GTAO grounding or fringe")
    series, reloads = read(proof / "capture.json"), read(proof / "reloads.json")
    require(series["peak_bytes"] <= 4*1024**3 and series["minimum_headroom_bytes"] >= 1024**3 and
            reloads["drift_bytes"] <= 64*1024**2, "VRAM guard")
    for i, sample in enumerate(series["samples"], 1):
        where = f"proof/start-{i:02}"
        require(files[where+"/report.json"] == sample["report_sha256"] and sample["tick"] == i and
                sample["changed_moving_pixels"] > 100 and sample["displacement_m"] > .01 and
                all(files[f"{where}/view-{k}/rgb.png"] == sample["rgb_sha256"][k] for k in range(3)),
                "stale benchmark")
    return {"ctests": ctests, "cycles_samples": cycles["samples"], "mesh_sha256": imported["mesh_sha256"],
            "peak_capture_bytes": series["peak_bytes"], "minimum_headroom_bytes": series["minimum_headroom_bytes"],
            "reload_drift_bytes": reloads["drift_bytes"], "reference_sha256": files["reference/cycles.png"]}
