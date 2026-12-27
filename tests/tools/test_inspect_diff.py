"""End-to-end gates against independent pixel fixtures and saved Wind measurements."""

import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]


class InspectDiff(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "result"

    def run_cli(self, code, *args):
        process = subprocess.run([sys.executable, "scripts/inspect_diff.py", *args, "--out", self.out],
                                 cwd=ROOT, capture_output=True, text=True, timeout=15)
        self.assertEqual(process.returncode, code, process.stderr + process.stdout)
        data = json.loads(process.stdout)
        self.assertEqual(data["status"], "FAIL" if code else "PASS")
        self.assertEqual(data["exit_code"], code)
        if code != 2:
            self.assertEqual(data, json.loads((self.out / "report.json").read_text()))
        return data

    def test_local_disaster_then_lossless_match(self):
        a, b = self.root / "a.png", self.root / "b.webp"
        pixels = np.full((256, 512, 3), 24, dtype="u1")
        Image.fromarray(pixels).save(a)
        pixels[103:107, 401:408, 1] = 241
        pixels[1, 0, 0] = 255
        Image.fromarray(pixels).save(b, lossless=True)
        data = self.run_cli(3, a, b, "--montage")
        self.assertEqual(data["failed"], ["PEAK", "CLUSTER"])
        self.assertEqual(data["top_error_bbox"], [401, 103, 408, 107])
        self.assertEqual(data["top_error_pixels"], 28)
        self.assertEqual(data["peak_xy"], [0, 1])
        self.assertEqual((data["p95_rgb8"], data["p99_rgb8"], data["max_rgb8"]), (0, 0, 231))
        self.assertAlmostEqual(data["mae_rgb8"], (28 * 217 + 231) / pixels.size)
        with Image.open(self.out / "heatmap.png") as heat:
            self.assertEqual(heat.size, (512, 256))
            self.assertEqual(np.count_nonzero(np.any(np.asarray(heat) != heat.getpixel((0, 0)), 2)), 29)
        with Image.open(self.out / "montage.png") as sheet:
            self.assertGreaterEqual(sheet.width, 3 * 512)
        self.assertEqual(self.run_cli(3, a, b, "--max-peak", "255")["failed"], ["CLUSTER"])
        self.assertEqual(self.run_cli(3, a, b, "--max-cluster", "28")["failed"], ["PEAK"])
        Image.open(a).save(b, lossless=True)
        match = self.run_cli(0, a, b)
        self.assertIsNone(match["top_error_bbox"])
        self.assertEqual(match["changed_pixels"], 0)

    def test_joining_diagonals_and_separate_islands(self):
        a, b = self.root / "a.png", self.root / "b.png"
        pixels = np.zeros((16, 16, 3), dtype="u1")
        Image.fromarray(pixels).save(a)
        for x, y in [(0, 0), (1, 1), (2, 2), (3, 1), (4, 0), (6, 0), (7, 0)]:
            pixels[y, x, 2] = 16
        Image.fromarray(pixels).save(b)
        data = self.run_cli(3, a, b)
        self.assertEqual((data["top_error_pixels"], data["top_error_bbox"]), (5, [0, 0, 5, 3]))

    def test_bad_input_replaces_stale_pass_and_preserves_capture(self):
        image = self.root / "source.png"
        Image.new("RGB", (10, 10)).save(image)
        self.run_cli(0, image, image)
        self.run_cli(2, image, self.root / "missing.png")
        dest = self.out / "report.json"
        self.assertEqual(json.loads(dest.read_text())["status"], "FAIL")
        dest.write_text('{"world_hash":"preserve"}')
        self.run_cli(2, image, image)
        self.assertEqual(json.loads(dest.read_text()), {"world_hash": "preserve"})

    def test_ev_sign_linear_peak_and_invalid_frames(self):
        a, b = [self.root / (name + ".rgba16f.bin") for name in "ab"]
        values = np.ones((4, 10, 4), dtype="<f2")
        values.tofile(a)
        values[2, 4, :3] *= 4
        values[2, 6, :3] /= 2
        values.tofile(b)
        args = (a, b, "--size", "10x4")
        diff = self.run_cli(3, *args)
        self.assertEqual((diff["min_ev"], diff["max_ev"], diff["max_abs_linear"]), (-1, 2, 3))
        with Image.open(self.out / "ev.png") as ev:
            hot, cold = ev.getpixel((4, 2)), ev.getpixel((6, 2))
            self.assertTrue(hot[0] > hot[2] and cold[2] > cold[0])
        values[:, :, :3] = np.arange(1, 11)[:, None] / 31
        values.tofile(a)
        values[:, :, :3] *= 4
        values.tofile(b)
        boundary = self.run_cli(0, *args, "--max-ev", "2", "--max-linear", "1",
                                "--max-cluster", "40", "--max-peak", "255", "--max-mae", "255")
        self.assertEqual(boundary["max_abs_ev"], 2)
        self.run_cli(0, a, a, "--size", "10x4")
        self.run_cli(2, a, b)
        values[0, 0, 0] = np.nan
        values.tofile(b)
        self.run_cli(2, *args)
        self.run_cli(2, *args, "--max-ev", "nan")

    @unittest.skipUnless(importlib.util.find_spec("OpenEXR"), "optional EXR bindings")
    def test_exr_highlights_are_not_clipped(self):
        import OpenEXR
        a, b = [self.root / (name + ".exr") for name in "ab"]
        rgb = np.full((16, 16, 3), 1000, dtype="f")
        OpenEXR.File({}, {"RGB": rgb}).write(str(a))
        rgb[1, 3] *= 2
        OpenEXR.File({}, {"RGB": rgb}).write(str(b))
        data = self.run_cli(3, a, b)
        self.assertEqual(data["max_abs_linear"], 1000)
        self.assertEqual(data["top_error_bbox"], [3, 1, 4, 2])
        self.assertEqual(data["max_abs_linear_xy"], [3, 1])
        self.run_cli(0, a, a)

    def test_measured_timings_only(self):
        capture = self.run_cli(0, "--timings", "reports/wind-1/capture.json")["timings"]
        self.assertAlmostEqual(capture["phases"]["wall"]["p95_ms"], 356.407789)
        self.assertIsNone(capture["phases"]["fs"])
        self.assertFalse(capture["warnings"])
        rebuild = self.run_cli(0, "--timings", "reports/wind-1/rebuild.json")["timings"]
        self.assertEqual(rebuild["phases"]["build"]["n"], 30)
        path = self.root / "timing.json"
        path.write_text(json.dumps({"elapsed_ms": 200, "gpu_ms": 2, "samples": 4,
                                    "views": [{"gpu_ms": 2}, {"gpu_ms": 3}],
                                    "timings": {"startup_ms": 5, "setup_ms": 6, "readback_ms": 1,
                                                "encode_ms": 25, "fs_ms": 135, "build_ms": 2}}))
        result = self.run_cli(0, "--timings", path)["timings"]
        self.assertTrue(all(result["phases"].values()))
        self.assertEqual(result["phases"]["gpu"]["wall_pct"], 2.5)
        self.assertIn("fs", result["warnings"][0])
        path.write_text(json.dumps({"samples": [{"ms": 150, "timings_ms": {"io": v}}
                                                for v in (1, 2, 1, 15, 2)]}))
        result = self.run_cli(0, "--timings", path)["timings"]
        self.assertEqual(result["phases"]["fs"]["median_ms"], 2)
        self.assertEqual(len(result["warnings"]), 1)
        self.assertIn("sample 4", result["warnings"][0])
        path.write_text('{"fs_ms":-1}')
        self.run_cli(2, "--timings", path)


if __name__ == "__main__":
    unittest.main()
