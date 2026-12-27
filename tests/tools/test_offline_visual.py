"""Small, decoded RGB, ID, depth and text controls. No display or renderer."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image, ImageDraw, PngImagePlugin

ROOT = Path(__file__).resolve().parents[2]
TARGET = 0x80000007
POSE = {"eye_m": [0, -3, 1], "target_m": [0, 0, 1], "vertical_fov_deg": 45}


class OfflineVisual(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.before = self.root / "before"
        self.after = self.root / "after"
        self.pair = ("--before", self.before, "--after", self.after)
        self.gate = ("--require-id", hex(TARGET), "--min-pixels", 12)

    def cli(self, expected, *args):
        process = subprocess.run([sys.executable, "-B", "scripts/preflight_visual.py", *map(str, args)],
                                 cwd=ROOT, capture_output=True, text=True, timeout=30)
        self.assertEqual(process.returncode, expected, process.stdout + process.stderr)
        self.assertNotIn("Traceback", process.stderr)
        data = json.loads(process.stdout)
        self.assertEqual(data["status"], "PASS" if not expected else "FAIL")
        self.assertEqual(data["exit_code"], expected)
        if expected == 3:
            self.assertTrue(data["failed"])
        return data

    def capture(self, root, positions, *, depth=True, flat=False):
        entries = []
        for i, x in enumerate(positions):
            view = root if flat else root / f"view-{i}"
            view.mkdir(parents=True, exist_ok=True)
            ids = np.ones((12, 24), dtype="<u4")
            distance = np.full(ids.shape, 7, dtype="<f4")
            pixels = np.full((*ids.shape, 3), 34, dtype="u1")
            if x is not None:
                obj = np.s_[4:7, x:x + 4]
                ids[obj] = TARGET
                distance[obj] = 3
                pixels[obj] = [231, 95, 10]
            ids.tofile(view / "id.u32.bin")
            if depth:
                distance.tofile(view / "depth.f32.bin")
            Image.fromarray(pixels).save(view / "rgb.png")
            entries.append({"width": 24, "height": 12, "camera_pose": POSE})
        report = entries[0] if flat else {"views": entries, "camera_pose": POSE, "status": "ok"}
        (root / "report.json").write_text(json.dumps(report))

    def test_occluded_view_then_visible_in_all_views(self):
        self.capture(self.after, [2, None, 4])
        failure = self.cli(3, self.after, *self.gate)
        self.assertEqual([v["visible_pixels"] for v in failure["views"]], [12, 0, 12])
        self.cli(0, self.after, *self.gate, "--view", 0, "--view", 2)
        self.cli(2, self.after, *self.gate, "--view", 3)
        self.capture(self.after, [2, 4, 6])
        self.assertEqual(len(self.cli(0, self.after, *self.gate)["views"]), 3)
        self.cli(3, self.after, "--require-id", TARGET, "--min-pixels", 13)
        (self.after / "view-1").rename(self.after / "hidden")
        self.cli(2, self.after, *self.gate)

    def test_raw_planes_and_report_are_checked_independently(self):
        self.capture(self.after, [4], flat=True)
        depth = self.after / "depth.f32.bin"
        original = np.fromfile(depth, "<f4").reshape(12, 24)
        for invalid in (0, -1, float("nan"), float("inf")):
            with self.subTest(depth=invalid):
                plane = original.copy()
                plane[4, 4] = invalid
                plane.tofile(depth)
                self.assertIn("depth", self.cli(2, self.after, *self.gate)["error"])
        depth.unlink()
        (self.after / "rgb.png").unlink()
        self.cli(0, self.after, *self.gate)
        path = self.after / "report.json"
        report = json.loads(path.read_text())
        for code in (False, 0.0, 3):
            path.write_text(json.dumps({**report, "exit_code": code}))
            self.assertIn("failed report", self.cli(2, self.after, *self.gate)["error"])
        path.write_text(json.dumps({**report, "visible_pixels": {str(TARGET): 100}}))
        self.assertIn("stale", self.cli(2, self.after, *self.gate)["error"])
        path.write_text(json.dumps(report))
        ids = self.after / "id.u32.bin"
        raw = ids.read_bytes()
        for bad in (raw[:-4], raw + b"!"):
            ids.write_bytes(bad)
            self.assertIn("byte count", self.cli(2, self.after, *self.gate)["error"])
        ids.write_bytes(raw)
        path.unlink()
        self.cli(0, ids, *self.gate)
        ids.write_bytes(bytes(len(raw)))
        self.cli(3, ids, *self.gate)

    def test_depth_must_lie_within_the_reported_camera(self):
        self.capture(self.after, [4], flat=True)
        path = self.after / "report.json"
        report = json.loads(path.read_text())
        report["camera_pose"].update(near_m=4, far_m=100)
        path.write_text(json.dumps(report))
        self.assertIn("camera range", self.cli(2, self.after, *self.gate)["error"])
        report["camera_pose"]["near_m"] = .1
        path.write_text(json.dumps(report))
        self.cli(0, self.after, *self.gate)

    def test_still_then_motion_only_in_the_target(self):
        self.capture(self.before, [3, 3])
        self.capture(self.after, [3, 3])
        png = self.after / "view-0/rgb.png"
        info = PngImagePlugin.PngInfo()
        info.add_text("state", "fresh capture")
        with Image.open(png) as source:
            image = source.copy()
        image.save(png, pnginfo=info)
        self.assertNotEqual(png.read_bytes(), (self.before / "view-0/rgb.png").read_bytes())
        self.cli(3, *self.pair)
        image.putpixel((22, 5), (0, 255, 0))
        image.save(png)
        self.cli(0, *self.pair, "--view", 0)
        self.cli(3, *self.pair, "--view", 0, *self.gate)
        self.cli(3, *self.pair, "--view", 0, "--box", "[0,0,20,12]")
        self.capture(self.after, [14, 3])
        failure = self.cli(3, *self.pair, *self.gate, "--motion")
        self.assertEqual([v["changed_motion"] for v in failure["views"]], [24, 0])
        self.capture(self.after, [14, 14])
        result = self.cli(0, *self.pair, *self.gate, "--motion", "--min-changed", 24)
        for view in result["views"]:
            for key in ("changed_rgb", "changed_ids", "changed_depth", "changed_motion"):
                self.assertEqual(view[key], 24)
        self.cli(3, *self.pair, *self.gate, "--min-changed", 25)

    def test_motion_requires_colocated_visible_change(self):
        self.capture(self.before, [3])
        self.capture(self.after, [3])
        folder = self.after / "view-0"
        path = folder / "rgb.png"
        with Image.open(path) as source:
            image = source.copy()
        image.putpixel((4, 5), (0, 0, 0))
        image.save(path)
        # A shading edit can be visible without moving the surface.
        self.cli(0, *self.pair, *self.gate)
        self.cli(3, *self.pair, *self.gate, "--motion")
        raw = folder / "depth.f32.bin"
        depth = np.fromfile(raw, "<f4").reshape(12, 24)
        depth[5, 5] += 1
        depth.tofile(raw)
        self.cli(3, *self.pair, *self.gate, "--motion")
        depth[5, 4] += .2
        depth.tofile(raw)
        row = self.cli(0, *self.pair, *self.gate, "--motion")["views"][0]
        self.assertEqual((row["changed_motion"], row["changed_ids"]), (1, 0))
        raw.unlink()
        self.cli(2, *self.pair, *self.gate)
        (self.before / "view-0/depth.f32.bin").unlink()
        self.capture(self.after, [14], depth=False)
        self.cli(0, *self.pair, *self.gate, "--motion")

    def test_camera_and_view_mismatch_cannot_fake_motion(self):
        self.capture(self.before, [1, 3])
        self.capture(self.after, [5, 7])
        path = self.after / "report.json"
        report = json.loads(path.read_text())
        report["views"][1]["camera_pose"]["eye_m"][1] = -2
        path.write_text(json.dumps(report))
        self.assertIn("camera changed", self.cli(2, *self.pair)["error"])
        del report["views"][1]["camera_pose"]
        path.write_text(json.dumps(report))
        self.assertIn("missing camera", self.cli(2, *self.pair)["error"])
        report["views"][1]["camera_pose"] = {}
        path.write_text(json.dumps(report))
        self.assertIn("invalid camera", self.cli(2, *self.pair)["error"])
        self.assertEqual(len(self.cli(0, *self.pair, "--view", 0)["views"]), 1)

    def test_clipped_and_blank_then_readable_label(self):
        screenshot = self.root / "window.png"
        path = self.root / "box.json"
        path.write_text(json.dumps({"box": [12, 2, 100, 25], "margin": 4,
                                    "min_ink": 40, "min_width": 25, "threshold": 110}))
        args = (screenshot, "--check-panel-clip", path)
        image = Image.new("RGB", (132, 28), "#23232d")
        image.save(screenshot)
        self.cli(3, *args)
        label = Image.new("RGB", (100, 22), "#23232d")
        ImageDraw.Draw(label).text((0, 0), "Pan camera", fill="white")
        cols = np.nonzero(np.asarray(label).min(axis=2) > 110)[1]
        # Cut through a real glyph at the exclusive right edge of the panel.
        last = int(cols[cols < cols.max() - 3].max())
        image.paste(label.crop((0, 0, last + 1, 22)), (99 - last, 2))
        image.save(screenshot)
        self.assertEqual(self.cli(3, *args)["views"][0]["panels"][0]["right_gap"], 0)
        image.paste(label, (95 - int(cols.max()), 2))
        image.save(screenshot)
        row = self.cli(0, *args, "--check-panel-clip", "[12,2,100,25]")["views"][0]
        self.assertEqual([p["right_gap"] for p in row["panels"]], [4, 4])
        Image.fromarray(255 - np.asarray(image)).save(screenshot)
        self.cli(0, screenshot, "--check-panel-clip", '{"box":[12,2,100,25],"dark":true}')

    def test_invalid_requests(self):
        self.capture(self.after, [3])
        for flags in [(), ("--require-id", 0), ("--require-id", 2**32),
                      ("--require-id", 1, "--min-pixels", 0), ("--motion",),
                      ("--check-panel-clip", "[0,0,25,10]"), ("--check-panel-clip", "[0,0,1.5,4]"),
                      ("--check-panel-clip", '{"box":[2,0,6,6],"margin":0}')]:
            with self.subTest(flags=flags):
                self.cli(2, self.after, *flags)
        self.cli(2, "--before", self.before)


if __name__ == "__main__":
    unittest.main()
