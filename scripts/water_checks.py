"""Run the existing gates in their own environments, one GPU client at a time."""

import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess as sp
import time
import xml.etree.ElementTree as ET

from editor_window import check, save, sha


class Checks:
    def __init__(self, root):
        self.root = root
        root.mkdir(parents=True)
        self.result = dict(schema=1, commands=[], tests={}, desktop={}, status="INCOMPLETE")

    def record(self):
        save(self.root/"checks.json", self.result)

    def run(self, *args):
        command = list(map(str, args))
        print(shlex.join(command), flush=True)
        start = time.monotonic()
        result = sp.run(command, stdout=sp.PIPE, stderr=sp.STDOUT, text=True, timeout=3600)
        ms = round((time.monotonic()-start)*1000, 2)
        self.result["commands"].append(dict(command=command, exit=result.returncode, ms=ms))
        self.record()
        print("exit", result.returncode, "in", ms, "ms", flush=True)
        if result.returncode:
            print(result.stdout[-3500:].replace(str(Path.cwd()), "."))
            raise SystemExit(result.returncode)
        return result.stdout

    def audit(self, name, path):
        audit = json.loads(path.read_text())
        check(audit["new_wind_windows"] == audit["launcher_exit"] == 0 and
              all(n == 0 for source in audit["wind_engine_windows"].values() for n in source.values())
              and audit["during_samples"] and set(audit["sources"]) == set(audit["nonempty_client_lists"]),
              f"Missing desktop observation or host window in {name}")
        self.result["desktop"][name] = dict(audit, sha256=sha(path))
        self.record()

    def isolated(self, name, *command):
        path = self.root/(name+"-desktop.json")
        log = self.run("python3", "-B", "scripts/headless_window.py", "--native", "--report",
                       path, "--", *command)
        self.audit(name, path)
        if name == "doctor":
            report, _ = json.JSONDecoder().raw_decode(log[log.index("{"):])
            check(report["status"] == "PASS" and report["vulkan"]["validate_sync"] and
                  report["vulkan"]["negative_test"] == "SYNC-HAZARD-WRITE-AFTER-WRITE",
                  "Missing validation self-test")
            save(self.root/"doctor.json", report)

    def builds(self, jobs):
        self.run("python3", "-B", "scripts/setup_deps.py", "--verify-only")
        self.run("python3", "-B", "scripts/setup_pbr.py", "--verify-only")
        for preset in ("cpu-only", "debug-asan", "debug-tsan", "release"):
            self.run("cmake", "--preset", preset)
            self.run("cmake", "--build", "--preset", preset, "-j", jobs)
            tests = Path("build")/preset/"water-tests.xml"
            tests.unlink(missing_ok=True)
            self.run("ctest", "--preset", preset, "-j", min(jobs, 4), "--output-on-failure",
                     "--output-junit", tests.name)
            cases = ET.parse(tests).findall("testcase")
            check(cases and all(t.get("status") == "run" and t.find("skipped") is None for t in cases),
                  f"Empty or skipped tests in {preset}")
            self.result["tests"][preset] = sorted(t.get("name") for t in cases)
        self.isolated("doctor", "python3", "-B", "scripts/wind_doctor.py")
        self.run("cmake", "--build", "--preset", "release", "--target", "format-check")
        self.run("python3", "-B", "scripts/tidy.py", "clang-tidy", "build/release", "-j", jobs,
                 "--report", self.root/"tidy.json")
        # test_verify_cpu launches the production four-preset CLI in this checkout.
        # Keep that run only after proving the tool suite generated a fresh receipt.
        cpu = Path("runs/verify_cpu.json")
        previous = cpu.stat().st_mtime_ns if cpu.exists() else None
        output = self.run("python3", "-B", "-m", "unittest", "discover", "-s", "tests/tools", "-v")
        count = re.search(r"Ran (\d+) tests", output)
        check(count and output.rstrip().endswith("OK"), "Skipped or missing tool tests")
        passed = re.findall(r"^(test_\w+) \(.+\) \.\.\. ok$", output, re.MULTILINE)
        check(len(passed) == int(count[1]) and "test_all_four_taps_have_to_pass" in passed,
              "Incomplete offline tool coverage")
        self.result["tool_tests"] = passed
        report = json.loads(cpu.read_text())
        check(cpu.stat().st_mtime_ns != previous and report["status"] == "PASS" and
              report["scope"] == "full" and report["privacy"]["hits"] == 0 and
              set(report["presets"]) == set(self.result["tests"]), "Missing fresh CPU gate")
        shutil.copyfile(cpu, self.root/"cpu.json")

    def visual(self, reference):
        if not reference:
            reference = self.root/"cycles"
            self.isolated("reference", "python3", "-B", "scripts/render_reference.py", "--out", reference)
        # Each script keeps its own host-side observer. Only the three legacy
        # presentation gates need a swapchain in the isolated compositor.
        for name, tool, args in (
                ("water", "verify_water", ["--compare"]),
                ("capture", "bench_capture", ["--clip"]),
                ("pbr", "verify_pbr", ["--clip", "--benchmark", "--reference", reference]),
                ("terrain", "verify_terrain", ["--clip", "--bench"]),
                ("headless", "verify_headless", []),
                ("editor", "verify_editor", ["--clip", "--bench"]),
                ("bridge", "verify_bridge", ["--clip", "--bench"]),
                ("grass", "verify_grass", ["--bench"])):
            target = self.root/name
            self.run("python3", "-B", f"scripts/{tool}.py", "--out", target, *args)
            self.audit(name, target/"desktop.json")
        self.run("python3", "-B", "scripts/check_water_evidence.py", self.root/"water",
                 "--bin", "build/release/bin", "--desktop", "--compare")
        self.run("python3", "-B", "scripts/check_grass_evidence.py", self.root/"grass",
                 "--bin", "build/release/bin", "--desktop")


def all_checks(root, reference, jobs):
    checks = Checks(root)
    checks.builds(jobs)
    checks.visual(reference)
    checks.result["status"] = "PASS"
    checks.record()
    print("PASS", root/"checks.json")
