"""Exercise the native simulation, then tamper with its actual CSV and SVG outputs."""

import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WindSimProbe(unittest.TestCase):
    def run_cli(self, code, *args):
        process = subprocess.run([sys.executable, "scripts/wind_sim_probe.py", *args], cwd=ROOT,
                                 text=True, capture_output=True, timeout=30)
        self.assertEqual(process.returncode, code, process.stderr + process.stdout)
        data = json.loads(process.stdout)
        self.assertEqual(data["status"], "FAIL" if code else "PASS")
        return data

    def test_native_readback_and_counterexamples(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            data = self.run_cli(0, "--out", out)
            self.assertLess(data["probe_ms"], 2000)
            self.assertEqual(data["files_written"], 6)
            self.assertEqual(data["rows"], {"field": 4608, "front": 4941, "bridge": 6})
            with (out / "bridge.csv").open() as stream:
                planks = list(csv.DictReader(stream))
            self.assertEqual([r["plank"] for r in planks if r["broken"] == "1"], ["6"])
            self.assertEqual(float(planks[-1]["stress_mpa"]), 20.625)
            for name in ("field", "front", "bridge"):
                with self.subTest(name=name):
                    svg, table = out / (name + ".svg"), out / (name + ".csv")
                    xml, raw = svg.read_text(), table.read_text()
                    svg.write_text(xml.replace("<rect ", "<missing ", 1))
                    self.assertIn("SVG", self.run_cli(3, "--check", out)["error"])
                    svg.write_text(xml)
                    lines = raw.splitlines()
                    table.write_text("\n".join(lines[:-1]))
                    self.assertIn("incomplete", self.run_cli(3, "--check", out)["error"])
                    column = {"field": 3, "front": 2, "bridge": 4}[name]
                    row = lines[-1].split(",")
                    for bad in ("nan", "inf", "-1"):
                        row[column] = bad
                        lines[-1] = ",".join(row)
                        table.write_text("\n".join(lines))
                        self.run_cli(3, "--check", out)
                    table.write_text(raw)
                    self.run_cli(0, "--check", out)
            rerun = self.run_cli(0, "--out", out)
            self.assertLess(rerun["elapsed_ms"], 2000)
            self.assertEqual(rerun["files_written"], 0)
            self.assertEqual(rerun["files_sha256"], data["files_sha256"])
            (out / "bridge.csv").write_text("stale")
            repair = self.run_cli(0, "--out", out)
            self.assertEqual(repair["files_written"], 1)
            self.assertEqual(repair["files_sha256"], data["files_sha256"])


if __name__ == "__main__":
    unittest.main()
