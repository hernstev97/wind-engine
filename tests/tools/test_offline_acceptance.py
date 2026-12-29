"""Exercise the real bundle CLI in an isolated project with no graphics client or SDK."""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class OfflineAcceptance(unittest.TestCase):
    def command(self, *args):
        return subprocess.check_output(args, cwd=self.root, text=True, stderr=subprocess.STDOUT).strip()

    def cli(self, *args, exit_code=0):
        proc = subprocess.run([sys.executable, "-B", "scripts/acceptance_bundle.py", *args],
                              cwd=self.root, text=True, capture_output=True, timeout=30)
        self.assertEqual(proc.returncode, exit_code, proc.stdout + proc.stderr)
        self.assertNotIn("Traceback", proc.stderr)
        if exit_code:
            self.assertNotIn("**PASS**", proc.stdout)
        return proc

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "offline checkout"
        scripts = self.root / "scripts"
        scripts.mkdir(parents=True)
        for name in ("acceptance_bundle.py", "setup_deps.py"):
            shutil.copyfile(ROOT / "scripts" / name, scripts / name)
        for script in ("bench_capture.py", "bench_rebuild.py"):
            shutil.copyfile(Path(__file__).with_name("acceptance_fixture.py"), scripts / script)
        (self.root / ".gitignore").write_text("runs/\nbuild/\n")
        (self.root / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.25)\nproject(offline NONE)\n")
        (self.root / "CMakePresets.json").write_text(json.dumps({
            "version": 6, "configurePresets": [{"name": "release", "generator": "Ninja",
                                                "binaryDir": "${sourceDir}/build/release"}],
            "buildPresets": [{"name": "release", "configurePreset": "release"}]}))
        self.color = self.root / "color"
        self.color.write_text("21")
        self.command("git", "init", "-q")
        self.commit("offline inputs")
        self.command("cmake", "--preset", "release")
        binaries = self.root / "build/release/bin"
        binaries.mkdir()
        for name in ("worldctl", "rendercheck", "wind_editor"):
            (binaries / name).write_bytes(name.encode())
        self.paint = binaries / "paint"
        self.paint.write_text("#!/bin/sh\necho 17\n")
        self.paint.chmod(0o755)
        self.bundle = self.root / "runs/bundles/example"
        self.path = self.bundle / "bundle.json"
        self.journal = self.bundle.with_name(".example.phases.json")
        self.events = self.root / "runs/events"
        self.stop = self.root / "runs/fail-rebuild"
        self.stop.parent.mkdir()
        self.label = ("--label", "example")
        self.addCleanup(self.unlock)

    def commit(self, msg):
        self.command("git", "add", ".")
        self.command("git", "-c", "user.name=fixture", "-c", "user.email=fixture",
                     "commit", "--no-gpg-sign", "-qm", msg)

    def unlock(self):
        for path in [self.bundle, *self.bundle.rglob("*")]:
            if path.exists() and not path.is_symlink():
                path.chmod(0o755 if path.is_dir() else 0o644)

    def reseal(self, data):
        self.unlock()
        self.path.write_text(json.dumps(data))
        (self.bundle / "bundle.sha256").write_text(digest(self.path))

    def test_review_requires_native_evidence(self):
        error = self.cli(*self.label, "--showcase-review", exit_code=2)
        self.assertIn("requires --label and --evidence", error.stderr)
        self.assertFalse(self.bundle.exists())
        self.cli(*self.label, "--robot", "--showcase-review", "--evidence", "runs/input", exit_code=2)
        self.assertFalse(self.bundle.exists())

    def test_resume_reuses_only_unchanged_successes(self):
        self.stop.touch()

        def run(*extra):
            self.cli(*self.label, *extra, exit_code=4)
            self.assertFalse(self.path.exists())
            phases = json.loads(self.journal.read_text())["phases"]
            self.assertEqual(phases["bench_rebuild"]["exit_code"], 4)
            seen = phases["bench_capture"]
            self.assertEqual(seen["phase_key"], "bench_capture")
            self.assertEqual(seen["exit_code"], 0)
            self.assertEqual(seen["binaries_sha256"]["paint"], digest(self.paint))
            self.assertEqual(seen["artifacts"]["proof/after/view-0/rgb.png"],
                             digest(self.bundle / "proof/after/view-0/rgb.png"))
            return seen

        first = run()
        self.assertEqual(first, run("--resume"))
        self.assertEqual(self.events.read_text().splitlines(), ["capture", "rebuild", "rebuild"])
        self.color.write_text("22")
        self.command("git", "add", "color")
        edited = run("--resume")
        self.assertNotEqual(first["inputs_sha256"], edited["inputs_sha256"])
        self.assertNotEqual(first["artifacts"], edited["artifacts"])
        self.paint.write_text("#!/bin/sh\necho 18\n")
        rebuilt = run("--resume")
        self.assertNotEqual(edited["inputs_sha256"], rebuilt["inputs_sha256"])
        self.assertNotEqual(edited["artifacts"], rebuilt["artifacts"])
        frame = self.bundle / "proof/after/view-0/rgb.png"
        frame.write_bytes(b"corrupt")
        self.assertEqual(rebuilt, run("--resume"))
        frame.unlink()
        self.stop.unlink()
        self.cli(*self.label, "--resume")
        self.assertEqual(self.events.read_text().splitlines().count("capture"), 5)
        self.assertFalse(self.journal.exists())
        self.assertIn("staged edits", self.cli("--handoff", self.path).stdout)
        pin = digest(self.path)
        self.assertIn("frozen", self.cli(*self.label, "--resume", exit_code=2).stderr)
        self.assertEqual(pin, digest(self.path))

    def test_handoff_uses_frozen_head_and_rejects_tampering(self):
        commit = self.command("git", "rev-parse", "HEAD")
        tree = self.command("git", "rev-parse", "HEAD^{tree}")
        result = json.loads(self.cli(*self.label).stdout)
        data = json.loads(self.path.read_text())
        self.color.write_text("24")
        self.commit("later checkout")
        pin = digest(self.path)
        self.assertEqual(json.loads(self.cli("--verify", self.path, "--sha256", pin).stdout), result)
        md = self.cli("--handoff", self.path, "--sha256", pin).stdout
        for word in (pin, commit, tree, f"Files verified {len(data['files'])}",
                     "5 negative controls", "30 rebuild tests", "**PASS**"):
            self.assertIn(word, md)
        self.assertNotIn(self.command("git", "rev-parse", "HEAD"), md)
        self.cli("--handoff", self.path, "--sha256", "0" * 64, exit_code=2)
        self.reseal(dict(data, git_head=commit[:7]))
        self.cli("--handoff", self.path, exit_code=2)
        self.reseal(dict(data, git_head=self.command("git", "rev-parse", "HEAD")))
        self.assertIn("commit tree", self.cli("--handoff", self.path, exit_code=2).stderr)
        self.reseal(dict(data, terrain={"changed_scene_pixels": 999999}))
        for mode in ("--verify", "--handoff"):
            self.assertIn("terrain", self.cli(mode, self.path, exit_code=2).stderr)
        data["phases"][-1]["exit_code"] = 4
        self.reseal(data)
        self.assertIn("phase", self.cli("--handoff", self.path, exit_code=2).stderr)
        data["phases"][-1]["exit_code"] = 0
        self.reseal(data)
        (self.bundle / "proof/feedback.json").write_text("{}")
        self.assertIn("SHA-256 mismatch", self.cli("--handoff", self.path, exit_code=2).stderr)

    def test_external_evidence_invalidation_and_incomplete_seal(self):
        evidence = self.root / "runs/extra"
        evidence.mkdir()
        (evidence / "git-tree").write_text(self.command("git", "write-tree"))
        report = {"status": "PASS", "exit_code": 0, "commands": [{"exit": 0}],
                  "presets": {"cpu-only": {"passed": ["test-a"]}}}
        (evidence / "cpu.json").write_text(json.dumps(report))
        args = (*self.label, "--evidence", evidence)
        self.stop.touch()
        self.cli(*args, exit_code=4)
        self.stop.unlink()
        report["presets"]["cpu-only"]["passed"].append("test-b")
        (evidence / "cpu.json").write_text(json.dumps(report))
        self.path.write_text("unsealed")
        result = self.cli(*args, "--resume")
        self.assertIn("run evidence", result.stderr)
        self.assertIn("reuse bench_capture", result.stderr)
        self.assertEqual(self.events.read_text().splitlines(), ["capture", "rebuild", "rebuild"])
        self.assertIn("2 CTest cases", self.cli("--handoff", self.path).stdout)

        # A valid seal cannot turn a JSON boolean into a successful exit.
        self.unlock()
        cpu = self.bundle / "evidence/cpu.json"
        data = json.loads(self.path.read_text())
        for invalid in (dict(report, exit_code=False), dict(report, commands=[{"exit": False}])):
            cpu.write_text(json.dumps(invalid))
            data["files"]["evidence/cpu.json"] = digest(cpu)
            self.reseal(data)
            self.assertIn("failed CPU evidence", self.cli("--handoff", self.path, exit_code=2).stderr)

    def test_legacy_verify_compare_and_handoff(self):
        self.cli(*self.label)
        old = self.root / "runs/old"
        self.unlock()
        shutil.copytree(self.bundle, old)
        data = json.loads(self.path.read_text())
        for key in ("git_head", "git_head_tree", "phases"):
            del data[key]
        self.reseal(data)
        self.cli("--verify", self.path)
        self.assertIn("legacy", self.cli("--handoff", self.path).stdout)
        result = json.loads(self.cli("--compare", self.path, old / "bundle.json").stdout)
        self.assertEqual(result["changed_files"], 0)
        data["git_tree"] = "0" * 40
        self.reseal(data)
        self.assertIn("no unique", self.cli("--handoff", self.path, exit_code=2).stderr)

    def test_interrupted_phase_and_unsafe_resume(self):
        self.stop.touch()
        self.cli(*self.label, exit_code=4)
        state = json.loads(self.journal.read_text())
        state["phases"]["bench_capture"]["exit_code"] = None
        self.journal.write_text(json.dumps(state))
        self.cli(*self.label, "--resume", exit_code=4)
        self.assertEqual(self.events.read_text().splitlines().count("capture"), 2)
        log = self.bundle / "bench_capture.log"
        log.unlink()
        log.symlink_to(self.color)
        self.assertIn("unsafe phase output", self.cli(*self.label, "--resume", exit_code=2).stderr)
        self.assertEqual(self.color.read_text(), "21")
        self.cli(*self.label, "--resume", "--terrain", exit_code=2)
        self.cli("--verify", self.path, "--resume", exit_code=2)
        self.cli("--label", "../outside", "--resume", exit_code=2)


if __name__ == "__main__":
    unittest.main()
