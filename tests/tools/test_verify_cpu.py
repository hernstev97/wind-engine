"""Negative controls use a private copy. The positive run exercises all four real presets."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from PIL import Image, PngImagePlugin

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from verify_cpu import PRESETS, decay_gate, tool_tests


class VerifyCpu(unittest.TestCase):
    def run_cli(self, root, code, *args):
        path = root / "runs/verify_cpu.json"
        process = subprocess.run([sys.executable, "scripts/verify_cpu.py", *args], cwd=root,
                                 capture_output=True, text=True, timeout=3600)
        self.assertEqual(process.returncode, code, process.stderr + process.stdout)
        data = json.loads(process.stdout)
        self.assertEqual(json.loads(path.read_text()), data)
        self.assertEqual(data["exit_code"], code)
        self.assertEqual(data["status"], "FAIL" if code else "PASS")
        return data

    def test_tampered_copy_then_real_checkout(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            subprocess.run(["git", "init", "--quiet"], cwd=root, check=True)
            files = subprocess.check_output(["git", "ls-files", "-co", "--exclude-standard", "-z"],
                                            cwd=ROOT, text=True)
            for path in filter(None, files.split("\0")):
                (root / path).parent.mkdir(exist_ok=True, parents=True)
                shutil.copyfile(ROOT / path, root / path)
            marker = "fixture" + "@" + "example.invalid"
            info = PngImagePlugin.PngInfo()
            info.add_text("marker", marker)
            Image.new("RGB", (16, 16)).save(root / "test.png", pnginfo=info)
            self.assertIn(marker.encode(), (root / "test.png").read_bytes())
            text = root / "leak.txt"
            text.write_text(marker)
            failure = self.run_cli(root, 3)
            self.assertEqual(failure["code"], "PRIVACY")
            self.assertEqual(failure["privacy"]["locations"],
                             [{"file": text.name, "line": 1, "rule": "email"}])
            self.assertNotIn(marker, json.dumps(failure))
            self.assertEqual(failure["commands"], [])
            text.unlink()
            clean = self.run_cli(root, 0, "--privacy-only")["privacy"]
            self.assertGreater(clean["binary_skipped"], 0)
            self.assertEqual(clean["hits"], 0)
        result = self.run_cli(ROOT, 0)
        self.assertEqual(result["scope"], "full")
        self.assertEqual(result["privacy"]["hits"], 0)
        self.assertEqual(set(result["presets"]), set(PRESETS))
        for name, sanitizer in PRESETS.items():
            preset = result["presets"][name]
            self.assertFalse(preset["graphics"])
            self.assertEqual(preset["sanitizer"], sanitizer)
            self.assertIn("contracts.headers", preset["passed"])
            self.assertIn("contracts.cpu_links", preset["passed"])
            self.assertIn("contracts.build_tools", preset["passed"])
            self.assertIn("test_still_then_motion_only_in_the_target", preset["tool_tests"])
            self.assertIn("test_resume_reuses_only_unchanged_successes", preset["tool_tests"])
            self.assertIn("worldctl", preset["cpu_targets"])
            self.assertEqual(preset["cpu_units"], result["hygiene"]["tidy"]["count"])
        self.assertEqual(len(result["hygiene"]["tidy"]["slowest"]), 5)
        for row in result["hygiene"]["tidy"]["slowest"]:
            self.assertGreater(row["cpu_ms"], 0)
            self.assertEqual(row["ms"], row["wall_ms"])
        self.assertEqual(result["hygiene"]["tidy"]["failed"], 0)
        self.assertTrue(result["hygiene"]["probe_tidy"])
        self.assertLessEqual(result["nature_bench"]["p95_ms"], 3)
        self.assertLessEqual(result["decay"]["ratio"], 2)

    def test_incomplete_offline_controls(self):
        with self.assertRaisesRegex(ValueError, "missing or skipped offline tool checks"):
            tool_tests("test_unrelated (Example.test_unrelated) ... ok\nRan 1 test in 0.1s\nOK\n")

    def test_decay_threshold_and_nonfinite_data(self):
        measurement = dict(active_cells=12288, cells=12288, quiet_ticks=3600, samples=300,
                           baseline_p95_ms=.1, settled_p95_ms=.2, residuals=0, subnormals=0)
        for key, value in [("settled_p95_ms", .2001), ("baseline_p95_ms", float("inf")),
                           ("settled_p95_ms", float("nan")), ("active_cells", 0), ("subnormals", 1),
                           ("residuals", 1), ("quiet_ticks", 60)]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                decay_gate({**measurement, key: value})
        self.assertEqual(decay_gate(measurement)["ratio"], 2)


if __name__ == "__main__":
    unittest.main()
