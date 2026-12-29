#!/usr/bin/env python3
"""Exercise real Vulkan, X11 presentation and cold-process capture. No mocked device."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import time

import numpy as np
from PIL import Image

from headless_window import isolate_window_tests, require_nested

ROOT = Path(__file__).resolve().parents[1]
SCENE = Path("examples/calibration/scene.json")
VIEWS = Path("examples/calibration/views.json")
GIB = 1024**3
SIZE = (960, 540)
AREA = np.s_[70:460, :, :]
MOVING = 1 << 31


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def save(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")


def decode(path):
    with Image.open(path) as image:
        check(image.mode == "RGB" and image.size == SIZE and image.format == "PNG", str(path))
        image.load()
        return np.array(image)


def read_plane(folder, filename, dtype):
    values = np.fromfile(folder / filename, dtype=dtype)
    check(values.size == math.prod(SIZE), f"Invalid {filename} byte count")
    return values.reshape(SIZE[::-1])


def marker(rgb):
    # Find the saturated cyan band from RGB alone. Exclude both editor toolbars.
    r, g, b = rgb[AREA].astype(np.float32).transpose(2, 0, 1)
    return (g > 115) & (g > r * 1.65) & (b > r * 1.5) & (g > b * .94)


def centroid(mask, y_offset=0):
    y, x = np.nonzero(mask)
    check(x.size > 100, "Insufficient visible marker pixels")
    return [float(x.mean()), float(y.mean() + y_offset)]


def pixel_evidence(rgb, ids, key):
    cyan = marker(rgb)
    obj = ids == key
    check((obj[70:460] & cyan).sum() > 0.97 * cyan.sum(), "Color does not coincide with ID")
    return {"rgb_centroid": centroid(cyan, 70), "id_centroid": centroid(obj),
            "cyan_pixels": int(cyan.sum()), "id_pixels": int(obj.sum())}


def verify_plane(z, ids, camera):
    # Reconstruct the analytic Z=0 ground hit from a separate CPU camera calculation.
    eye = np.array(camera["eye_mm"]) / 1000
    forward = np.array(camera["target_mm"]) / 1000 - eye
    forward /= np.linalg.norm(forward)
    right = np.cross(forward, [0, 0, 1])
    right /= np.linalg.norm(right)
    up = np.cross(right, forward)
    rows = (np.arange(SIZE[1]) + .5) / SIZE[1]
    slope = (1 - 2 * rows) * math.tan(math.radians(camera["vertical_fov_deg"] / 2))
    predicted = -eye[2] / (forward[2] + slope * up[2])
    sample = (ids == 1) & (z > 5) & (z < 15)
    check(sample.sum() > 50000, "Insufficient visible ground")
    error = np.abs(z - predicted[:, None])[sample]
    # Sample zero can differ from pixel center by a fraction of a pixel with MSAA.
    p99 = float(np.quantile(error, .99))
    check(p99 < .06, f"Depth is not metric camera-space Z: P99 {p99} m")
    return p99


def verify_views(folder, report):
    check(len(report["views"]) == 3, "Missing camera")
    check(report["camera_pose"] == report["views"][0]["camera_pose"], "Hero pose mismatch")
    checks = []
    objects = set(report["object_ids"].values())
    rotor = report["object_ids"]["tower"] | MOVING
    expected = objects | {rotor, 1}
    poses = json.loads(VIEWS.read_text())["views"]
    for index, (view, pose) in enumerate(zip(report["views"], poses, strict=True)):
        where = folder / f"view-{index}"
        for key in ["eye", "target"]:
            check(np.allclose(view["camera_pose"][key + "_m"], np.array(pose[key + "_mm"]) / 1000),
                  "Camera mismatch")
        check(view["camera_pose"]["vertical_fov_deg"] == pose["vertical_fov_deg"], "FOV mismatch")
        z = read_plane(where, "depth.f32.bin", "<f4")
        ids = read_plane(where, "id.u32.bin", "<u4")
        check(np.isfinite(z).all() and np.array_equal(ids == 0, z == 0), "Depth and ID disagree")
        check((z >= 0).all() and np.ptp(z[z > 0]) > 5, "Invalid depth range")
        unique, counts = np.unique(ids, return_counts=True)
        measured = {str(i): int(n) for i, n in zip(unique, counts) if i}
        check(measured == view["visible_pixels"], "Visibility counter mismatch")
        check(set(map(int, measured)) == expected and min(measured.values()) > 500,
              "Missing or occluded object")
        debug = decode(where / "id.png")
        colors = set()
        for key in expected:
            samples = debug[ids == key]
            check((samples == samples[0]).all(), "ID debug color not stable")
            colors.add(tuple(samples[0]))
        check(len(colors) == len(expected), "Ambiguous debug IDs")
        for name in ("rgb", "depth", "normal", "lighting", "albedo", "roughness"):
            image = decode(where / f"{name}.png")
            check(np.ptp(image) > 40 and image.std() > 4, f"Inactive {name} attachment")
        check(view["visible_draws"] > 0 and view["gpu_ms"] > 0, "Empty GPU pass")
        checks.append({"view": index, "ground_depth_p99_error_m": verify_plane(z, ids, pose),
                       "files_sha256": {file.name: sha(file) for file in sorted(where.iterdir())}})
    check(len({c["files_sha256"]["rgb.png"] for c in checks}) == 3, "Repeated views")
    return checks


def live_metrics(report, validated=False):
    check("device" in report and report["device"], "No physical device")
    check(report["budget_source"] == "VK_EXT_memory_budget" and report["budget_checks"] > 1,
          "The hardware benchmark needs measured heap data")
    check(0 < report["allocation_bytes"] <= report["vram_used_bytes"] <=
          report["vram_peak_bytes"] <= 4 * GIB, "VRAM accounting")
    check(report["vram_budget_bytes"] - report["vram_used_bytes"] >= GIB, "Headroom")
    check(report["validation_errors"] == report["validation_warnings"] == report["sync_errors"] == 0,
          "Validation reported diagnostics")
    check(report["validate_sync"] == validated, "Unexpected validation state")


def motion_metrics(report):
    check(report["changed_moving_pixels"] > 100 and report["tip_displacement_m"] > .01
          and report["motion_sample_ticks"] > 0, "Motion is not active")


def response(proc, expected, code):
    if proc.returncode == 4 and (expected != 4 or code != "VRAM_CAP"):
        print(proc.stdout, proc.stderr, file=sys.stderr)
        raise SystemExit(4)
    try:
        report = json.loads(proc.stdout)
    except ValueError as exc:
        raise RuntimeError(f"No valid stdout for {proc.args}: {proc.stderr[:1500]}") from exc
    check(proc.returncode == report["exit_code"] == expected and report["code"] == code,
          f"{proc.args}: expected {expected} {code}, got {proc.returncode} {report['code']}\n"
          f"{proc.stderr[:1500]}")
    check(report["schema"] == 1 and report["status"] == ("error" if expected else "ok"),
          "CLI protocol mismatch")
    return report


class Proof:
    busy_retries = 0

    def __init__(self, binary_dir, output, views=VIEWS):
        self.bin = binary_dir
        self.out = output
        self.views = views
        self.env = dict(os.environ, SDL_VIDEO_DRIVER="x11",
                        VK_LAYER_PATH=str(ROOT / ".cache/deps/validation/share/vulkan/explicit_layer.d"),
                        __GL_SHADER_DISK_CACHE_PATH=str(ROOT / ".cache/shader-cache"),
                        XDG_CACHE_HOME=str(ROOT / ".cache/desktop"))
        for cache in [".cache/shader-cache", ".cache/desktop"]:
            (ROOT / cache).mkdir(parents=True, exist_ok=True)
        self.out.mkdir(parents=True, exist_ok=False)
        self.events = []
        self.binaries = {name: sha(self.bin / name) for name in ["rendercheck", "wind_editor", "worldctl"]}

    def invoke(self, tool, *args, expected=0, code="OK", timeout=15, env=None, label=None):
        if tool == "wind_editor":
            require_nested(env or self.env)
        command = [self.bin / tool, *args]
        # A contended lock means no device was opened. Keep every rejection
        # in the log. Never repeat a started render, slow sample or OOM.
        for attempt in range(self.busy_retries + 1):
            start = time.perf_counter_ns()
            proc = subprocess.run(command, env=env or self.env, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, text=True, timeout=timeout, check=False)
            ms = (time.perf_counter_ns() - start) / 1e6
            if (tool != "rendercheck" or code == "GPU_BUSY" or proc.returncode != 5 or
                    attempt == self.busy_retries or json.loads(proc.stdout).get("code") != "GPU_BUSY"):
                break
            busy = response(proc, 5, "GPU_BUSY")
            check(not busy["device"] and ms < 2000, "Busy device did not reject promptly")
            self.events.append({"command": list(map(str, command)), "exit": 5, "ms": ms,
                                "code": "GPU_BUSY", "diagnostic": proc.stderr})
            time.sleep(.5)
        report = response(proc, expected, code)
        self.events.append({"command": list(map(str, command)), "exit": proc.returncode,
                            "ms": ms, "code": report["code"], "world_hash": report["world_hash"]})
        if expected:
            save(self.out / f"{label or code}.json", report)
            (self.out / f"{label or code}.stderr.txt").write_text(proc.stderr)
        return report, ms

    def capture(self, scene, folder, *args, views=None):
        report, ms = self.invoke("rendercheck", "capture", scene, "--views", views or self.views,
                                 "--out", folder, *args)
        check(report == json.loads((folder / "report.json").read_text()), "Disk and stdout disagree")
        return report, ms

    def reject_cameras(self):
        data = VIEWS.read_bytes()
        overflow = json.loads(data)
        overflow["views"][0]["eye_mm"][0] = 2**64 - 1
        vertical = json.loads(data)
        pose = vertical["views"][1]
        pose["eye_mm"][:2] = pose["target_mm"][:2]
        invalid = {"CAMERA_UNSIGNED": json.dumps(overflow).encode(),
                   "CAMERA_NUL": data + b'\x00{"outside":1}',
                   "CAMERA_VERTICAL": json.dumps(vertical).encode(),
                   "CAMERA_DUPLICATE": b'{"schema":1,' + data.lstrip()[1:],
                   "CAMERA_SIZE": data + b' ' * 65536}
        destination = self.out / "invalid-views"
        for name, content in invalid.items():
            source = self.out / (name.lower() + ".json")
            source.write_bytes(content)
            report, _ = self.invoke("rendercheck", "--views", source, "--out", destination,
                                    expected=2, code="INVALID_INPUT", label=name)
            check(not report["device"] and not destination.exists(), f"Accepted {name}")

    def negative(self):
        self.reject_cameras()
        empty = self.out / "no-layers"
        empty.mkdir()
        missing, _ = self.invoke("rendercheck", "--validate", expected=5, code="VALIDATION_MISSING",
                                 env=dict(self.env, VK_LAYER_PATH=str(empty.resolve())))
        check(not missing["device"] and not missing["validate_sync"], "Silent validation fallback")
        self.invoke("rendercheck", "--max-vram-mb", "4097", expected=2, code="INVALID_INPUT")
        hazard, _ = self.invoke("rendercheck", "--test-sync-hazard", expected=3, code="SYNC_HAZARD")
        check(hazard["validate_sync"] and hazard["sync_errors"] == hazard["validation_errors"] == 1
              and hazard["validation_message_id"] == "SYNC-HAZARD-WRITE-AFTER-WRITE"
              and "vkCmdFillBuffer" in (self.out / "SYNC_HAZARD.stderr.txt").read_text(),
              "Validation layer did not catch the exact omitted barrier")
        cap, _ = self.invoke("rendercheck", "--validate", "--max-vram-mb", "1",
                             expected=4, code="VRAM_CAP")
        check(cap["vram_cap_bytes"] == 1024**2 and cap["budget_source"] == "VK_EXT_memory_budget"
              and cap["rejected_bytes"] + cap["vram_used_bytes"] > cap["vram_cap_bytes"]
              and cap["validation_errors"] == 0, "No evidence of allocation rejection")
        inactive = self.out / "inactive"
        self.invoke("rendercheck", "--no-motion", "--verify-motion", "--out", inactive,
                    expected=3, code="INACTIVE_MOTION")
        check(not inactive.exists(), "Inactive frame published")
        stop, stopped = self.out / "stop.json", self.out / "stopped.json"
        save(stop, {"schema": 1, "id": "test-stop", "op": "stop"})
        revision, _ = self.invoke("worldctl", "apply", SCENE, "--command", stop, "--out", stopped)
        paused, _ = self.invoke("rendercheck", "capture", stopped, "--verify-motion",
                                "--out", inactive, expected=3, code="INACTIVE_MOTION", label="STOPPED")
        check(not inactive.exists() and paused["world_hash"] == revision["world_hash"],
              "Stop command did not freeze the renderer")
        hidden = json.loads(SCENE.read_text())
        hidden["commands"][0]["position_mm"] = [0, 0, -6000]
        save(self.out / "hidden.json", hidden)
        self.invoke("rendercheck", "capture", self.out / "hidden.json", "--verify-motion",
                    "--out", inactive, expected=3, code="INACTIVE_MOTION", label="OCCLUDED")
        check(not inactive.exists(), "Hidden frame published")

    def playback(self, *flags):
        from window_probe import Window

        # The first generated ID is already in use. Compare the three real keyboard
        # transactions with the CLI, including an undo followed by a redo.
        scene = json.loads(SCENE.read_text())
        scene["commands"][-1]["id"] = "editor-1"
        source = self.out / "playback.json"
        save(source, scene)
        step = self.out / "step.json"
        state = source
        sequence = [("stop", ("space",)), ("undo", ("Control_L", "z")),
                    ("redo", ("Control_L", "Shift_L", "z"))]
        revisions = []
        for index, (op, _) in enumerate(sequence, 2):
            save(step, {"schema": 1, "id": f"editor-{index}", "op": op})
            saved = self.out / f"playback-{op}.json"
            result, _ = self.invoke("worldctl", "apply", state, step, "--out", saved)
            check(result["playing"] == (op == "undo"), f"Unexpected CLI state after {op}")
            revisions.append(result["world_hash"])
            state = saved
        check(revisions[0] == revisions[2] != revisions[1], "CLI redo lost the stop command")
        command = [self.bin / "wind_editor", source, "--validate", "--frames", "600", *flags]
        start = time.perf_counter_ns()
        with subprocess.Popen(command, env=require_nested(self.env), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True) as editor:
            window = Window(editor)
            try:
                initial = window.wait(lambda img: np.max(img[500:520, 20:220]) > 180)
                previous = initial
                badge, button = np.s_[480:532, 8:270], np.s_[16:53, 68:140]
                # Compare the entire rendered hash, including its last glyph.
                # The translucent background also contains moving scene pixels.
                def hash_text(img):
                    text = img[498:520, 20:300]
                    return np.where(text.max(axis=2, keepdims=True) > 180, text, 0)

                for op, keys in sequence:
                    window.shortcut(*keys)
                    frame = window.wait(lambda img:
                                        np.count_nonzero(img[badge] != previous[badge]) > 70 and
                                        np.count_nonzero(img[button] != previous[button]) > 25)
                    Image.fromarray(frame).save(self.out / f"playback-{op}.png")
                    if op == "undo":
                        check(np.array_equal(hash_text(initial), hash_text(frame)), "Undo badge mismatch")
                        window.wait(lambda img: np.count_nonzero(img[AREA] != frame[AREA]) > 1000)
                    else:
                        check(not np.array_equal(hash_text(initial), hash_text(frame)), "Unchanged stop hash")
                        # Observe a full interval with enough time for several animation ticks.
                        time.sleep(.15)
                        later = window.pixels()
                        check(later is not None and np.array_equal(later[AREA], frame[AREA]),
                              f"Rotor moved during {op}")
                    previous = frame
            finally:
                window.close()
                try:
                    out, err = editor.communicate(timeout=6)
                except subprocess.TimeoutExpired:
                    editor.terminate()
                    raise
        report = response(subprocess.CompletedProcess(command, editor.returncode, out, err), 0, "OK")
        live_metrics(report, validated=True)
        check(not report["playing"] and report["world_hash"] == revisions[-1],
              "Editor redo differs from worldctl")
        self.events.append({"command": list(map(str, command)), "exit": editor.returncode,
                            "ms": (time.perf_counter_ns() - start) / 1e6, "code": report["code"],
                            "world_hash": report["world_hash"], "cli_revisions": revisions})

    def culling(self):
        # Aim away from the rig, across just the north-east chunk. Count the
        # actual indirect commands and cross-check the resulting integer plane.
        poses = json.loads(VIEWS.read_text())
        poses["views"][0] = {"eye_mm": [21000, 23000, 3000], "target_mm": [29000, 30000, 0],
                             "vertical_fov_deg": 30}
        views, folder = self.out / "corner.json", self.out / "corner"
        save(views, poses)
        report, _ = self.invoke("rendercheck", "capture", SCENE, "--views", views,
                                "--validate", "--tick", "0", "--out", folder)
        live_metrics(report, validated=True)
        draws = [view["visible_draws"] for view in report["views"]]
        ids = read_plane(folder / "view-0", "id.u32.bin", "<u4")
        check(draws[0] == 1 and min(draws[1:]) > 1 and set(np.unique(ids)) == {0, 1},
              "Indirect culling did not isolate the corner chunk")
        return draws

    def observe_change(self, source, before):
        from window_probe import Window

        # The fixed tick eliminates animation as an explanation for the measured change.
        folder = self.out / "editor"
        command = [self.bin / "wind_editor", source, "--tick", "0", "--watch", "--validate",
                   "--out", folder]
        editor_start = time.perf_counter_ns()
        with subprocess.Popen(command, env=require_nested(self.env), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True) as editor:
            window = Window(editor)
            try:
                old = window.wait(lambda p: np.array_equal(p[AREA], before[AREA])
                                  and np.max(p[500:520, 20:220]) > 180)
                busy, busy_ms = self.invoke("rendercheck", "--out", self.out / "busy",
                                            expected=5, code="GPU_BUSY", timeout=2)
                check(busy_ms < 2000 and not busy["device"] and editor.poll() is None
                      and not (self.out / "busy").exists(), "Second process did not fail fast")
                revision = json.loads(source.read_text())
                # A rejected revision must keep the previous image and report an editor error.
                temporary = source.with_suffix(".pending")
                save(temporary, {"schema": 999})
                temporary.replace(source)
                rejected = window.wait(lambda p: np.array_equal(p[AREA], old[AREA]) and
                                       np.count_nonzero(p[475:528, :240, 0] > 220) >
                                       np.count_nonzero(old[475:528, :240, 0] > 220) + 35)
                unknown = json.loads(SCENE.read_text())
                unknown["commands"][0]["prefab"] = "missing"
                save(temporary, unknown)
                temporary.replace(source)
                # This time parsing succeeds, but the prefab cannot be drawn.
                window.wait(lambda p: np.array_equal(p[AREA], old[AREA]) and
                            np.count_nonzero(p[480:528, :260] != rejected[480:528, :260]) > 120)
                item = next(c for c in revision["commands"] if c["id"] == "east")
                start = time.perf_counter_ns()
                item["position_mm"] = [-2550, 1900, 0]
                save(temporary, revision)
                temporary.replace(source)

                def changed(image):
                    pixels = marker(image)
                    return pixels[:, :460].sum() > 125 and pixels[:, 600:].sum() < 10

                new = window.wait(changed)
                to_window = (time.perf_counter_ns() - start) / 1e6
            finally:
                window.close()
                try:
                    out, err = editor.communicate(timeout=8)
                except subprocess.TimeoutExpired:
                    editor.terminate()
                    raise
            editor_ms = (time.perf_counter_ns() - editor_start) / 1e6
            proc = subprocess.CompletedProcess(command, editor.returncode, out, err)
            report = response(proc, 0, "OK")
            self.events.append({"command": list(map(str, command)), "exit": editor.returncode,
                                "ms": editor_ms, "code": report["code"], "world_hash": report["world_hash"]})
        # No GPU overlap. This duration also includes editor readback, encoding and teardown.
        after_folder = self.out / "after"
        after, _ = self.capture(source, after_folder, "--validate", "--tick", "0", "--verify-motion")
        after_rgb = decode(after_folder / "view-0/rgb.png")
        to_png = (time.perf_counter_ns() - start) / 1e6
        Image.fromarray(old).save(self.out / "window-before.png")
        Image.fromarray(new).save(self.out / "window-after.png")
        live_metrics(report, validated=True)
        live_metrics(after, validated=True)
        motion_metrics(after)
        check(report["scene_reloads"] == 1 and report["rejected_reloads"] == 2 and
              report["presented_frames"] >= 3, "Hot reload did not preserve the rejected revision")
        check(np.array_equal(new[AREA], after_rgb[AREA]), "Displayed scene differs from offscreen")
        check(np.array_equal(decode(folder / "view-0/window.png"), after_rgb), "Swapchain mismatch")
        for name in ["depth.f32.bin", "id.u32.bin"]:
            check(sha(folder / "view-0" / name) == sha(after_folder / "view-0" / name),
                  "Window and offscreen buffers differ")
        return report, after, to_window, to_png, busy_ms

    def feedback(self):
        source = self.out / "scene.json"
        source.write_bytes(SCENE.read_bytes())
        initial, _ = self.invoke("worldctl", "validate", source)
        folder = self.out / "before"
        before, _ = self.capture(source, folder, "--tick", "0", "--validate", "--verify-motion")
        live_metrics(before, validated=True)
        motion_metrics(before)
        prior_rgb = decode(folder / "view-0/rgb.png")
        prior_ids = read_plane(folder / "view-0", "id.u32.bin", "<u4")
        before_files = verify_views(folder, before)
        check(initial["world_hash"] == before["world_hash"], "Input revision mismatch")
        editor, after, window_ms, png_ms, busy_ms = self.observe_change(source, prior_rgb)
        updated, _ = self.invoke("worldctl", "validate", source)
        check(initial["world_hash"] != updated["world_hash"] == editor["world_hash"] == after["world_hash"],
              "The new revision was not displayed by both processes")
        check(before["object_ids"] == after["object_ids"] == editor["object_ids"], "Unstable object ID")
        marker_id = before["object_ids"]["east"]
        after_files = verify_views(self.out / "after", after)
        changed = self.out / "after/view-0"
        new_ids = read_plane(changed, "id.u32.bin", "<u4")
        new_rgb = decode(changed / "rgb.png")
        a = pixel_evidence(prior_rgb, prior_ids, marker_id)
        b = pixel_evidence(new_rgb, new_ids, marker_id)
        deltas = {key: math.dist(a[key], b[key]) for key in ["rgb_centroid", "id_centroid"]}
        check(min(deltas.values()) > 250, "Marker displacement too small")
        check(not np.any((new_ids == marker_id) & (prior_ids == marker_id)), "Marker left a ghost")
        tower = before["object_ids"]["tower"]
        for object_id in (before["object_ids"]["west"], tower, tower | MOVING):
            check(np.array_equal(prior_ids == object_id, new_ids == object_id), f"ID {object_id} moved")
        check(not np.array_equal(new_rgb, prior_rgb), "Stale RGB")
        for label, data in [("before", a), ("after", b)]:
            observed = centroid(marker(decode(self.out / f"window-{label}.png")), 70)
            check(math.dist(observed, data["rgb_centroid"]) < .1, "Screen marker mismatch")
            data["window_centroid"] = observed
        result = {
            "e2e_change_to_window_ms": window_ms, "e2e_change_to_png_ms": png_ms,
            "gpu_busy_ms": busy_ms, "marker_id": marker_id, "displacement_px": deltas,
            "before": {**a, "world_hash": initial["world_hash"], "views": before_files},
            "after": {**b, "world_hash": updated["world_hash"], "views": after_files},
            "editor": {"world_hash": editor["world_hash"], "presented": editor["presented_frames"],
                       "accepted": editor["scene_reloads"], "rejected": editor["rejected_reloads"],
                       "window_sha256": sha(self.out / "window-after.png")},
        }
        save(self.out / "feedback.json", result)
        print(f"Change to displayed pixels {window_ms:.2f} ms, through PNG decode {png_ms:.2f} ms, "
              f"RGB shift {deltas['rgb_centroid']:.2f} px, GPU_BUSY {busy_ms:.2f} ms", flush=True)
        self.invoke("rendercheck", "--out", folder, expected=2, code="OUTPUT_EXISTS")
        check(verify_views(folder, before) == before_files, "Existing capture overwritten")
        return before

    def shadow_toggle(self, reference):
        folder = self.out / "shadows-off"
        toggled, _ = self.capture(SCENE, folder, "--tick", "0", "--validate", "--no-shadows")
        live_metrics(toggled, validated=True)
        changes = []
        for i in range(3):
            off = folder / f"view-{i}"
            on = self.out / "before" / f"view-{i}"
            for same in ["depth.f32.bin", "id.u32.bin", "albedo.png", "normal.png"]:
                check(sha(off / same) == sha(on / same), f"Unrelated change to {same}")
            changed = np.any(decode(off / "rgb.png") != decode(on / "rgb.png"), axis=2)
            changes.append(int(changed.sum()))
            check(changes[-1] > 1000 and not toggled["shadows"] and reference["shadows"],
                  "No measurable shadow response")
        print(f"Shadow toggle changed {changes} RGB pixels", flush=True)
        return changes

    def run(self, clip):
        if clip:
            from window_probe import record
            record(self.bin, self.out / "motion", self.env)
        self.negative()
        reference = self.feedback()
        self.playback("--no-auto-exposure")
        draws = self.culling()
        changes = self.shadow_toggle(reference)
        check(self.binaries == {name: sha(self.bin / name) for name in self.binaries},
              "Binaries changed during verification")
        save(self.out / "checks.json", {"binaries": self.binaries, "commands": self.events,
                                        "corner_visible_draws": draws, "shadow_changed_pixels": changes})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--out", type=Path, default=Path("runs") / f"proof-{time.time_ns()}")
    parser.add_argument("--clip", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    isolate_window_tests(args.out)
    proof = Proof(args.bin, args.out)
    proof.run(args.clip)
    print("Verified", proof.out)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, TimeoutError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
