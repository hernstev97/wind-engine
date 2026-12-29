"""Configure a disposable Wind checkout with a new CPU module and exercise real tools."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class BuildTools(unittest.TestCase):
    @classmethod
    def run_tool(cls, *cmd, code=0):
        proc = subprocess.run(cmd, cwd=cls.root, text=True, capture_output=True, timeout=90)
        if proc.returncode != code or "Traceback" in proc.stderr:
            raise AssertionError(f"{cmd}: exit {proc.returncode}\n{proc.stdout}\n{proc.stderr}")
        return proc.stdout + proc.stderr

    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name) / "test checkout"
        cls.root.mkdir()
        for path in (".gitignore", ".clang-tidy", "CMakeLists.txt", "CMakePresets.json",
                     "deps.lock.json", "THIRD_PARTY_NOTICES.md"):
            shutil.copyfile(ROOT / path, cls.root / path)
        for folder in ("cmake", "scripts", "engine", "tools/worldctl", "tests",
                       ".cache/deps/jolt", ".cache/deps/json"):
            shutil.copytree(ROOT / folder, cls.root / folder)
        cls.module = cls.root / "engine/tide"
        cls.module.mkdir()
        (cls.module / "CMakeLists.txt").write_text("""
add_library(tide STATIC one.cpp two.cpp three.cpp four.cpp)
wind_target(tide)
target_sources(tide PRIVATE
  "$<$<CONFIG:Debug>:${CMAKE_CURRENT_SOURCE_DIR}/five.cpp>"
  "$<$<NOT:$<CONFIG:Debug>>:five.cpp>")
target_include_directories(tide PUBLIC .)
if(BUILD_TESTING)
  add_executable(tide_test ../../tests/tide/main.cpp)
  wind_target(tide_test)
  target_link_libraries(tide_test PRIVATE tide)
endif()
""")
        (cls.module / "inner.hpp").write_text("#pragma once\n")
        (cls.module / "outer.hpp").write_text('#pragma once\n#include "inner.hpp"\n')
        (cls.module / "one.cpp").write_text('#include "outer.hpp"\nint one() { return 1; }\n')
        for stem in ("two", "three", "four", "five"):
            (cls.module / f"{stem}.cpp").write_text(f"int {stem}() {{ return 2; }}\n")
        (cls.root / "tests/tide").mkdir()
        (cls.root / "tests/tide/main.cpp").write_text('#include "outer.hpp"\nint main() { return 0; }\n')
        cls.run_tool("git", "init", "-q")
        cls.run_tool("git", "add", ".")
        commit = ("git", "-c", "user.name=fixture", "-c", "user.email=fixture",
                  "commit", "--no-gpg-sign", "-qam")
        cls.run_tool(*commit, "test input")
        (cls.module / "four.cpp").write_text("int four() { return 4; }\n")
        cls.run_tool(*commit, "upstream only")
        cls.upstream = cls.run_tool("git", "rev-parse", "HEAD").strip()
        cls.run_tool("git", "switch", "--detach", "HEAD~1")
        cls.run_tool("cmake", "--preset", "cpu-only")
        cls.build = cls.root / "build/cpu-only"
        cls.db = cls.build / "compile_commands.json"
        cls.manifest = json.loads((cls.build / "wind_modules.json").read_text())
        cls.audit = (sys.executable, "scripts/check_build.py", cls.build, "OFF", "")

        # A small mixed database keeps the real tidy runs cheap. Only the six
        # fixture units are CPU targets. The seventh stands for a full-build TU.
        cls.focus = cls.root / "build/mixed"
        cls.focus.mkdir()
        targets = [t for t in cls.manifest["targets"] if t["name"] in {"tide", "tide_test"}]
        (cls.focus / "wind_modules.json").write_text(json.dumps({"schema": 1, "targets": targets}))
        units = [d for d in json.loads(cls.db.read_text()) if "/tide/" in d["file"]]
        cls.extra = cls.root / "tests/render/example.cpp"
        cls.extra.write_text("int example() { return 0; }\n")
        units.append({"directory": str(cls.root), "file": str(cls.extra),
                      "arguments": ["clang++", "-std=c++20", "-c", str(cls.extra)]})
        (cls.focus / "compile_commands.json").write_text(json.dumps(units))
        cls.tidy = (sys.executable, "scripts/tidy.py", "clang-tidy", cls.focus, "-j", "2")

    def test_configured_source_paths(self):
        release = self.root / "build/release-cpu"
        self.run_tool("cmake", "--preset", "cpu-only", "-B", release, "-DCMAKE_BUILD_TYPE=Release")
        for build in (self.build, release):
            manifest = json.loads((build / "wind_modules.json").read_text())
            target = next(t for t in manifest["targets"] if t["name"] == "tide")
            self.assertCountEqual(target["sources"], [
                f"engine/tide/{stem}.cpp" for stem in ("one", "two", "three", "four", "five")])

    def test_auto_discovery_and_link_contract(self):
        self.run_tool(*self.audit)
        paths = {t["name"]: self.build / t["binary"] for t in self.manifest["targets"]}
        self.assertIn("tide", paths)
        self.assertIn("tide_test", paths)
        ctest = json.loads(self.run_tool("ctest", "--test-dir", self.build, "--show-only=json-v1"))
        command = next(t["command"] for t in ctest["tests"] if t["name"] == "contracts.cpu_links")
        self.assertLessEqual(set(paths.values()), set(map(Path, command[2:])))
        self.assertIn("libJolt.a", {Path(p).name for p in command[2:]})
        self.run_tool("cmake", "--build", self.build, "--target", "tide", "-j", "2")
        self.run_tool(*command[:2], paths["tide"])
        # An unresolved graphics symbol in an archive requires no SDK or device.
        source = self.module / "two.cpp"
        self.addCleanup(source.write_text, source.read_text())
        source.write_text('extern "C" bool SDL_Init(unsigned);\nint two() { return SDL_Init(0); }\n')
        self.run_tool("cmake", "--build", self.build, "--target", "tide", "-j", "2")
        failure = self.run_tool(*command[:2], paths["tide"], code=1)
        self.assertIn("Invalid CPU dependencies for libtide.a", failure)
        self.assertIn("SDL_Init", failure)

    def test_missing_and_conflicting_flags(self):
        original = self.db.read_text()
        self.addCleanup(self.db.write_text, original)
        for suffix, old, new, error in [
            ("tide/five.cpp", "-fno-fast-math", "", "missing flags"),
            ("tide/main.cpp", "-ffp-contract=off", "-ffp-contract=on", "Conflicting"),
            ("worldctl/main.cpp", "-fno-associative-math", "", "missing flags"),
            ("sim/simulation_tests.cpp", "-fno-fast-math", "-fno-fast-math -Ofast", "Conflicting"),
        ]:
            with self.subTest(suffix=suffix):
                entries = json.loads(original)
                unit = next(d for d in entries if d["file"].endswith(suffix))
                self.assertIn(old, unit["command"])
                unit["command"] = unit["command"].replace(old, new)
                self.db.write_text(json.dumps(entries))
                result = self.run_tool(*self.audit, code=1)
                self.assertIn(error, result)
                self.assertIn(suffix, result)

    def test_unregistered_source(self):
        extra = self.module / "forgotten.cpp"
        self.addCleanup(extra.unlink)
        extra.write_text("int forgot() { return 0; }\n")
        self.assertIn("forgotten.cpp", self.run_tool(*self.audit, code=1))

    def test_default_cpu_filter_timings_and_tidy_failure(self):
        report = self.focus / "timings.json"
        self.assertIn("7 translation units, 0 failed", self.run_tool(*self.tidy))
        out = self.run_tool(*self.tidy, "--cpu-only", "--report", report)
        self.assertIn("6 translation units, 0 failed", out)
        times = json.loads(report.read_text())["slowest"]
        self.assertEqual(len(times), 5)
        self.assertEqual(times, sorted(times, key=lambda row: -row["wall_ms"]))
        for row in times:
            self.assertEqual(row["ms"], row["wall_ms"])
            self.assertGreater(row["wall_ms"], 0)
            self.assertGreater(row["cpu_ms"], 0)
            self.assertIn(f"wall {row['wall_ms']:10.2f} ms  CPU (user+sys) {row['cpu_ms']:10.2f} ms"
                          f"  {row['source']}", out)
        self.addCleanup(self.extra.write_text, self.extra.read_text())
        self.extra.write_text("#error full-build failure\n")
        self.assertIn("1 failed", self.run_tool(*self.tidy, code=1))
        self.assertIn("0 failed", self.run_tool(*self.tidy, "--cpu-only"))

    def test_parallel_tidy_accounts_for_only_its_own_child(self):
        worker = self.focus / "timing probe"
        worker.write_text(f"#!{sys.executable}\n" + """
from pathlib import Path
import sys, time

def wait_for(path):
    deadline = time.monotonic() + 10
    while not path.exists():
        if time.monotonic() > deadline:
            raise TimeoutError(path)
        time.sleep(.005)

ready, done = (Path(__file__).with_name(k) for k in ('ready', 'done'))
if Path(sys.argv[-1]).stem == 'one':
    ready.touch()
    wait_for(done)
    time.sleep(.15)
else:
    wait_for(ready)
    start = time.process_time()
    while time.process_time() - start < .15:
        pass
    done.touch()
    print('diagnostic' * 20000)
    sys.exit(7)
""")
        worker.chmod(0o755)
        report = self.focus / "parallel.json"
        out = self.run_tool(sys.executable, "scripts/tidy.py", worker, self.focus, "-j", "2",
                            "--files", self.module / "one.cpp", self.module / "two.cpp",
                            "--report", report, code=1)
        self.assertIn("diagnostic" * 20000, out)
        rows = {Path(r["source"]).stem: r for r in json.loads(report.read_text())["slowest"]}
        sleeper, busy = rows["one"], rows["two"]
        self.assertEqual((sleeper["exit"], busy["exit"]), (0, 7))
        self.assertGreaterEqual(busy["cpu_ms"], 145)
        self.assertGreater(sleeper["wall_ms"] - sleeper["cpu_ms"], 120)
        self.assertLess(sleeper["cpu_ms"], busy["cpu_ms"] / 2)

    def test_changed_includes_transitive_consumers(self):
        cmd = (*self.tidy, "--cpu-only", "--changed", "HEAD")
        self.assertIn("Selected 0", self.run_tool(*cmd))
        header = self.module / "inner.hpp"
        self.addCleanup(header.write_text, header.read_text())
        header.write_text("#pragma once\nstruct Level {};\n")
        result = self.run_tool(*cmd)
        self.assertIn("Selected 2", result)
        self.assertIn("engine/tide/one.cpp", result)
        self.assertIn("tests/tide/main.cpp", result)
        self.assertNotIn("two.cpp", result)
        upstream = self.run_tool(*self.tidy, "--cpu-only", "--changed", self.upstream)
        self.assertIn("Selected 2", upstream)
        self.assertNotIn("four.cpp", upstream)
        self.assertIn("Selected 1", self.run_tool(*self.tidy, "--files", "engine/tide/two.cpp"))
        self.assertIn("Selected 3", self.run_tool(*self.tidy, "--changed", "HEAD"))

    def test_missing_header_and_stale_database(self):
        header = self.module / "inner.hpp"
        self.addCleanup(header.write_text, header.read_text())
        header.unlink()
        self.assertIn("Cannot read includes", self.run_tool(*self.tidy, "--changed", "HEAD", code=2))
        db = self.focus / "compile_commands.json"
        self.addCleanup(db.write_text, db.read_text())
        db.write_text(json.dumps(json.loads(db.read_text())[1:]))
        self.assertIn("CPU sources missing", self.run_tool(*self.tidy, "--cpu-only", code=2))

    def test_invalid_inputs(self):
        for args, message in [(("--changed", "not-a-wind-ref"), "Invalid --changed"),
                              (("--files", "missing.cpp"), "Missing file"),
                              (("-j", "0"), "positive")]:
            with self.subTest(args=args):
                self.assertIn(message, self.run_tool(*self.tidy, *args, code=2))
        manifest = self.focus / "wind_modules.json"
        self.addCleanup(manifest.write_text, manifest.read_text())
        manifest.unlink()
        self.assertIn("wind_modules.json", self.run_tool(*self.tidy, "--cpu-only", code=2))
        self.assertIn("Selected 1", self.run_tool(*self.tidy, "--files", self.extra))


if __name__ == "__main__":
    # CTest invokes this file directly. Discovery already finds these modules.
    from test_offline_acceptance import OfflineAcceptance
    from test_offline_visual import OfflineVisual
    from test_headless import Headless
    from test_fixed_lighting import FixedLighting
    from test_grass import GrassBudgets, GrassReadback
    from test_meshlets import Meshlets

    unittest.main()
