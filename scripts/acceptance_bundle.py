#!/usr/bin/env python3
"""Run or resume acceptance phases, freeze their evidence, verify, compare or hand off snapshots."""

import argparse
import fcntl
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

import numpy as np
from PIL import Image

from setup_deps import ROOT, require, sha256

BUNDLES = Path("runs/bundles")
MANIFEST = "bundle.json"
SEAL = "bundle.sha256"
NEGATIVES = {"SYNC_HAZARD": 3, "VALIDATION_MISSING": 5, "INACTIVE_MOTION": 3,
             "GPU_BUSY": 5, "VRAM_CAP": 4}


def read(path):
    return json.loads(path.read_text())


def tree():
    # Allow a fully staged review before commit. No unrecorded source inputs.
    status = subprocess.check_output(["git", "status", "--porcelain", "--no-renames",
                                      "--untracked-files=all", "-z"]).split(b"\0")
    require(all(line[1:2] == b" " for line in status if line), "stage all changes before freezing")
    return subprocess.check_output(["git", "write-tree"], text=True).strip()


def inventory(root, *, bundle=False):
    require(root.is_dir() and not root.is_symlink(), f"expected regular directory: {root}")
    files = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        require(not path.is_symlink(), f"unexpected symlink: {name}")
        if path.is_dir() or (bundle and name in (MANIFEST, SEAL)):
            continue
        require(path.is_file(), f"not a regular file: {name}")
        files[name] = sha256(path)
    return files


def atomic_write(path, text):
    # Keep interrupted writes out of the artifact inventory.
    with tempfile.NamedTemporaryFile("w", dir=BUNDLES, delete_on_close=False) as pending:
        pending.write(text)
        pending.close()
        Path(pending.name).replace(path)


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, allow_nan=False).encode()).hexdigest()


def artifact_hashes(root, outputs):
    files = {}
    for name in outputs:
        path = root / name
        require(not path.is_symlink(), f"unsafe phase output: {name}")
        if path.is_file():
            files[name] = sha256(path)
        else:
            children = inventory(path)
            require(children, f"empty phase output: {name}")
            files.update({f"{name}/{child}": digest for child, digest in children.items()})
    return files


class Phases:
    """Only the calling code declares commands and owns paths. The journal is data."""

    def __init__(self, root, resume, workload):
        self.root = root
        self.journal = root.with_name(f".{root.name}.phases.json")
        self.workload = workload
        self.records = {}
        self.completed = []
        require(not self.journal.is_symlink() and not (root / MANIFEST).is_symlink() and
                not (root / SEAL).is_symlink(), "unsafe resume path")
        if resume:
            require(not (root / SEAL).exists(), "frozen label, use a new label")
            require(self.journal.is_file(), "no phase journal for this label")
            state = read(self.journal)
            require(state["schema"] == 1 and state["workload"] == workload and isinstance(state["phases"], dict),
                    "different workload, use the original options or a new label")
            self.records = state["phases"]
        else:
            self.save()

    def save(self):
        state = {"schema": 1, "workload": self.workload, "phases": self.records}
        atomic_write(self.journal, json.dumps(state, indent=2) + "\n")

    def run(self, key, inputs, binaries, outputs, action):
        """Bind each phase to its own inputs and tools, including untracked file bytes."""
        require(outputs and len(set(outputs)) == len(outputs) and
                all(Path(name).name == name and name not in ("", ".", "..", MANIFEST, SEAL)
                    for name in outputs) and
                all(key != p["phase_key"] and not set(outputs).intersection(p["artifacts"])
                    for p in self.completed), "invalid or overlapping phase outputs")
        require(all(not (self.root / name).is_symlink() for name in outputs), "unsafe phase output")

        def binding():
            tools = {name: sha256(path) for name, path in binaries.items()}
            signature = fingerprint([key, inputs(), tools, outputs])
            return {"phase_key": key, "inputs_sha256": signature, "binaries_sha256": tools}

        spec = binding()
        previous = self.records.get(key)
        if (previous and type(previous.get("exit_code")) is int and previous["exit_code"] == 0 and
                all(previous.get(k) == v for k, v in spec.items())):
            try:
                cached = {**spec, "exit_code": 0, "artifacts": artifact_hashes(self.root, outputs)}
            except (OSError, ValueError):
                cached = None
            if cached == previous:
                print(f"reuse {key}", file=sys.stderr)
                self.completed.append({**spec, "exit_code": 0, "artifacts": list(outputs)})
                return

        print(f"run {key}", file=sys.stderr)
        # Invalidate first, even if a signal arrives during cleanup or the command.
        record = self.records[key] = {**spec, "exit_code": None, "artifacts": {}}
        self.save()
        try:
            for name in outputs:
                path = self.root / name
                if path.is_dir():
                    shutil.rmtree(path)
                else:
                    path.unlink(missing_ok=True)
            action()
            require(binding() == spec, f"inputs changed during {key}")
            record.update(artifacts=artifact_hashes(self.root, outputs), exit_code=0)
        except subprocess.CalledProcessError as error:
            record["exit_code"] = error.returncode
            raise
        except (OSError, RuntimeError, ValueError, subprocess.SubprocessError):
            record["exit_code"] = 2
            raise
        finally:
            self.save()
        self.completed.append({**spec, "exit_code": 0, "artifacts": list(outputs)})

    def files(self):
        files = inventory(self.root, bundle=True)
        expected = {name: digest for entry in self.completed
                    for name, digest in self.records[entry["phase_key"]]["artifacts"].items()}
        require(files == expected, "changed or unexpected phase artifacts")
        return files


def changed_pixels(a, b):
    with Image.open(a) as left, Image.open(b) as right:
        require(left.format == right.format == "PNG", "expected PNG")
        if left.size != right.size:
            return "resized"
        return int(np.any(np.asarray(left.convert("RGBA")) != np.asarray(right.convert("RGBA")),
                          axis=2).sum())


def duration(value, name):
    require(type(value) in (float, int) and math.isfinite(value) and value > 0, f"invalid {name}")
    return value


def terrain_summary(proof, feedback, files, metrics, version):
    """Recompute the edited area from captured pixels without using a GPU or a live checkout."""
    from pbr_readback import matches_scene
    from terrain_pixels import CONTROLS, compare_effect, compare_projection, verify_views
    from verify_gpu import AREA, live_metrics, motion_metrics

    # Keep pre-HDR snapshots comparable without accepting an incomplete HDR capture.
    require(version in (1, 2) and (version == 2) == ("proof/before/view-0/hdr.rgba16f.bin" in files),
            "unknown terrain proof revision")
    require(metrics["capture_p95_ms"] < 2000 and metrics["reload_p95_ms"] <= 250 and
            metrics["rebuild_p95_ms"] < 3000, "terrain timing budget exceeded")
    ids, depths, images = [], [], []
    for side, revision in (("before", 8), ("after", 9)):
        report = read(proof / side / "report.json")
        require(report["revision"] == feedback[side]["revision"] == revision and report["tick"] == 0,
                "wrong terrain revision or tick")
        live_metrics(report, validated=True)
        motion_metrics(report)
        if version == 2:
            require(verify_views(proof / side, report, proof.parent / "source") == feedback[side]["views"],
                    f"stale terrain report: {side}")
        folder = proof / side / "view-0"
        ids.append(np.fromfile(folder / "id.u32.bin", "<u4").reshape(540, 960))
        depths.append(np.fromfile(folder / "depth.f32.bin", "<f4").reshape(540, 960))
        with Image.open(folder / "rgb.png") as rgb, Image.open(proof / f"window-{side}.png") as window:
            frame = np.asarray(rgb.convert("RGB"))
            images.append(frame[AREA])
            displayed = np.asarray(window.convert("RGB"))
            require(matches_scene(displayed, frame) if version == 2 else
                    np.array_equal(displayed[AREA], frame[AREA]), "terrain window and PNG differ")
    for name in feedback["after"]["views"][0]["files_sha256"]:
        require(files[f"proof/editor/view-0/{name}"] == files[f"proof/after/view-0/{name}"],
                f"editor attachment differs: {name}")
    for name in ("applied.json", "restarted.json", "editor/report.json"):
        state = read(proof / name)
        require(state["revision"] == 9 and state["world_hash"] == feedback["after"]["world_hash"],
                f"stale terrain revision: {name}")
    lifted = (ids[0] == 2) & (ids[1] == 1)
    count = int(lifted.sum())
    pixels = int(np.any(images[0] != images[1], axis=2).sum())
    require(pixels == feedback["changed_scene_pixels"] and pixels > 4000 and
            count == feedback["water_to_terrain_pixels"] and count > 2000 and
            np.median(depths[0][lifted] - depths[1][lifted]) > 1, "missing raised terrain")
    effects = read(proof / "effects.json")
    controls = CONTROLS if version == 2 else ("triplanar", "wetness", "reflections", "water")
    for effect in controls:
        folder = proof / ("no-" + effect.replace("_", "-"))
        disabled = read(folder / "report.json")
        live_metrics(disabled, validated=True)
        require(disabled["world_hash"] == feedback["before"]["world_hash"] and
                all(disabled[key] == (key != effect) for key in controls) and
                len(disabled["views"]) == 3 and effects[effect] == [
                    compare_effect(effect, proof / f"before/view-{i}", folder / f"view-{i}", view)
                    for i, view in enumerate(disabled["views"])],
                f"missing terrain negative: {effect}")
    require(effects["projection"] == compare_projection(proof / "cone", proof / "xy-only"),
            "stale projection control")
    return {"changed_scene_pixels": pixels, "water_to_terrain_pixels": count}


def rebuild_p95(root):
    rebuild = read(root / "rebuild.json")
    samples = rebuild["samples"]
    times = sorted(duration(sample["ms"], "rebuild") for sample in samples)
    require(len(times) == 30 and times[28] == rebuild["nearest_rank_p95_ms"] < 3000 and
            all(s["test_exit"] == 0 for s in samples) and len({s["binary_sha256"] for s in samples}) == 30,
            "incomplete rebuild series")
    return times[28]


def robot_summary(root, files):
    from check_robot_evidence import verify as check_robot

    measured = check_robot(root / "proof", root / "bin", root / "source")
    feedback = measured["feedback"]
    gameplay = [row for row in measured["gameplay"] if row["gtao"]]
    metrics = {key: feedback[key] for key in ("e2e_change_to_window_ms", "e2e_change_to_png_ms")}
    metrics.update(capture_p95_ms=measured["capture_p95_ms"], reload_p95_ms=measured["warm"]["p95_ms"],
                   rebuild_p95_ms=rebuild_p95(root), fps_min=min(row["fps"] for row in gameplay),
                   **{key: max(row[key] for row in gameplay)
                      for key in ("gpu_p95_ms", "post_p95_ms", "frame_max_ms")})
    return {"binaries_sha256": {name[4:]: digest for name, digest in files.items() if name.startswith("bin/")},
            "revisions": {side: feedback[side][1] for side in ("before", "after")},
            "changed_rgb_pixels": feedback["pixels"], "metrics": metrics, "robot": measured}


def review_summary(root, files):
    from showcase_review import feedback, measure

    review = measure(root)
    require(review == read(root / "review.json"), "inconsistent showcase review")
    sample = feedback(root)
    metrics = {key: duration(sample[key], key) for key in
               ("e2e_change_to_window_ms", "e2e_change_to_png_ms")}
    require(metrics["e2e_change_to_window_ms"] <= metrics["e2e_change_to_png_ms"], "invalid feedback times")
    metrics["rebuild_p95_ms"] = rebuild_p95(root)
    return {"binaries_sha256": {name[4:]: digest for name, digest in files.items() if name.startswith("bin/")},
            "revisions": {side: state[1] for side, state in zip(("before", "after"), sample["editor"])},
            "changed_rgb_pixels": sample["changed_rgb_pixels"], "metrics": metrics, "showcase_review": review}


def summary(root, files):
    if "review.json" in files:
        return review_summary(root, files)
    proof = root / "proof"
    if "proof/robot.json" in files:
        return robot_summary(root, files)
    feedback = read(proof / "feedback.json")
    checks = read(proof / "checks.json")
    capture = read(proof / "capture.json")
    binaries = {name[4:]: digest for name, digest in files.items() if name.startswith("bin/")}
    require(checks["binaries"] == capture["binaries_sha256"] and
            all(binaries[name] == checks["binaries"][name]
                for name in ("rendercheck", "wind_editor", "worldctl")), "stale capture binaries")
    for code, expected in NEGATIVES.items():
        raw = read(proof / f"{code}.json")
        require(raw["code"] == code and raw["exit_code"] == expected and
                f"proof/{code}.stderr.txt" in files, f"missing negative evidence: {code}")

    revisions = {}
    for side in ("before", "after"):
        revision = feedback[side]["world_hash"]
        require(revision and revision == read(proof / side / "report.json")["world_hash"],
                f"wrong {side} revision")
        revisions[side] = revision
        require(len(feedback[side]["views"]) == 3, f"incomplete {side} views")
        for i, view in enumerate(feedback[side]["views"]):
            require({"rgb.png", "id.u32.bin", "depth.f32.bin"} <= view["files_sha256"].keys(),
                    f"incomplete {side} view {i}")
            for name, digest in view["files_sha256"].items():
                path = f"proof/{side}/view-{i}/{name}"
                require(files[path] == digest, f"stale capture: {path}")
    require(files["proof/editor/view-0/window.png"] == files["proof/after/view-0/rgb.png"],
            "stale swapchain capture")
    require(revisions["before"] != revisions["after"] == feedback["editor"]["world_hash"]
            and files["proof/window-after.png"] == feedback["editor"]["window_sha256"],
            "stale window or revision")
    pixels = changed_pixels(proof / "before/view-0/rgb.png", proof / "after/view-0/rgb.png")
    require(isinstance(pixels, int) and pixels > 0, "unchanged or resized hero image")

    metrics = {key: duration(feedback[key], key) for key in
               ("e2e_change_to_window_ms", "e2e_change_to_png_ms")}
    require(metrics["e2e_change_to_window_ms"] <= metrics["e2e_change_to_png_ms"],
            "PNG arrived before the serialized window proof")
    for label, series, key in (("capture", capture, "wall_ms"),
                               ("reload", read(proof / "reloads.json"), "ms"),
                               ("rebuild", read(root / "rebuild.json"), "ms")):
        times = sorted(duration(sample[key], label) for sample in series["samples"])
        require(len(times) == 30 and times[28] == series["nearest_rank_p95_ms"], f"bad {label} P95")
        metrics[label + "_p95_ms"] = times[28]
    result = {"binaries_sha256": binaries, "revisions": revisions, "changed_rgb_pixels": pixels,
              "metrics": metrics}
    if checks.get("reference") == "pbr":
        from pbr_bundle import verify as verify_pbr
        result["pbr"] = verify_pbr(root, files, metrics)
    if checks.get("workload") == "terrain":
        result["terrain"] = terrain_summary(proof, feedback, files, metrics,
                                            checks.get("terrain_revision", 1))
    return result


def verified_bundle(path, pin=None):
    root = path.parent
    require(path.name == MANIFEST and path.is_file() and (root / SEAL).is_file()
            and not path.is_symlink() and not (root / SEAL).is_symlink(),
            "expected regular bundle.json and bundle.sha256")
    raw = path.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    require(digest == (root / SEAL).read_text().strip() and (pin is None or digest == pin),
            "bundle.json SHA-256 mismatch")
    data = json.loads(raw)
    require(data["schema"] == 1 and re.fullmatch("[0-9a-f]{40}(?:[0-9a-f]{24})?", data["git_tree"]),
            "invalid schema or tree")
    files = inventory(root, bundle=True)
    for name in sorted(files.keys() | data["files"].keys()):
        require(name in files and files[name] == data["files"].get(name), f"SHA-256 mismatch: {name}")
    if "evidence/git-tree" in files:
        require((root / "evidence/git-tree").read_text().strip() == data["git_tree"],
                "stale supplemental evidence")
    measured = summary(root, files)
    for kind in ("pbr", "terrain", "robot", "showcase_review"):
        require((kind in data) == (kind in measured), f"inconsistent {kind} evidence")
    for key, value in measured.items():
        require(data[key] == value, f"inconsistent {key}")
    if {"phases", "git_head", "git_head_tree"} & data.keys():
        require(all(re.fullmatch("[0-9a-f]{40}", data[key]) for key in ("git_head", "git_head_tree")),
                "invalid Git HEAD or commit tree")
        verify_phases(data)
    return data, digest


def verify(path, pin=None):
    return verified_bundle(path, pin)[0]


def verify_phases(data):
    seen = set()
    owned = set()
    for phase in data["phases"]:
        key = phase["phase_key"]
        require(key not in seen and re.fullmatch("[a-zA-Z0-9_.-]+", key) and
                type(phase["exit_code"]) is int and phase["exit_code"] == 0 and
                re.fullmatch("[0-9a-f]{64}", phase["inputs_sha256"]) and
                all(re.fullmatch("[0-9a-f]{64}", h) for h in phase["binaries_sha256"].values()),
                "invalid phase record")
        seen.add(key)
        if key == "release" or "proof" in phase["artifacts"]:
            require(all(phase["binaries_sha256"].get(name) == digest
                        for name, digest in data["binaries_sha256"].items()), "stale phase binaries")
        outputs = phase["artifacts"]
        require(isinstance(outputs, list) and outputs and len(set(outputs)) == len(outputs)
                and not owned.intersection(outputs),
                "missing or overlapping phase artifacts")
        owned.update(outputs)
    require(owned == {name.split("/")[0] for name in data["files"]} and
            {"release", "source", "bench_rebuild"} <= seen, "incomplete phase manifest")


def head():
    return subprocess.check_output(["git", "rev-parse", "HEAD", "HEAD^{tree}"],
                                   cwd=ROOT, text=True).splitlines()


def run_script(root, script, *args):
    log = root / f"{script}.log"
    with log.open("x") as stream:
        proc = subprocess.run([sys.executable, "-B", f"scripts/{script}.py", *args],
                              stdout=stream, stderr=subprocess.STDOUT)
    print(log.read_text(), file=sys.stderr, end="")
    proc.check_returncode()


def create(label, pbr=False, reference=None, look=None, *, terrain=False, evidence=None, strace=None,
           resume=False, robot=False, showcase_review=False):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*", label), "invalid label")
    require(BUNDLES.resolve() == ROOT / BUNDLES, "unsafe bundles directory")
    root = BUNDLES / label
    source = tree()
    commit, committed_tree = head()
    workload = {"scene": "pbr" if pbr else "terrain" if terrain else "robot" if robot else "calibration",
                "evidence": bool(evidence), "look": bool(look)}
    if showcase_review:
        require(evidence, "showcase review requires --evidence")
        workload["scene"] = "showcase_review"
    continuing = resume and root.exists()
    if not continuing:
        root.mkdir(parents=True, exist_ok=False)
    # Serialize writers for just this label. No graphics lock is involved.
    directory = os.open(root, os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        fcntl.flock(directory, fcntl.LOCK_EX | fcntl.LOCK_NB)
        phases = Phases(root, continuing, workload)
        collect(phases, source, pbr, reference, look, terrain, evidence, strace,
                robot=robot, showcase_review=showcase_review)
        require(source == tree() and head() == [commit, committed_tree], "source changed during run")
        files = phases.files()
        data = {"schema": 1, "git_head": commit, "git_head_tree": committed_tree, "git_tree": source,
                "phases": phases.completed, **summary(root, files), "files": files}
        verify_phases(data)
        path = root / MANIFEST
        atomic_write(path, json.dumps(data, indent=2, allow_nan=False) + "\n")
        atomic_write(root / SEAL, sha256(path) + "\n")
        for item in root.rglob("*"):
            item.chmod(item.stat().st_mode & 0o555)
        root.chmod(root.stat().st_mode & 0o555)
        phases.journal.unlink()
        return path
    finally:
        os.close(directory)


def collect(phases, source, pbr, reference, look, terrain, evidence, strace, *,
            robot=False, showcase_review=False):
    root = phases.root

    def checked_tree():
        require(tree() == source, "source changed during run")
        return source

    # Always refresh the incremental build before deciding which binary hashes match.
    subprocess.run(["cmake", "--build", "--preset", "release", "-j", "12"],
                   stdout=sys.stderr, check=True)
    release = Path("build/release/bin")
    binaries = {p.name: p for p in release.iterdir()}
    require(binaries and all(p.is_file() and not p.is_symlink() for p in binaries.values()),
            "expected regular release binaries")
    phases.run("release", lambda: {}, binaries, ["bin"],
               lambda: shutil.copytree(release, root / "bin", symlinks=True))
    require(inventory(root / "bin") == inventory(release), "stale copied binaries")

    def export():
        archive = subprocess.check_output(["git", "archive", "--format=tar", source])
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            tar.extractall(root / "source", filter="data")

    phases.run("source", checked_tree, {}, ["source"], export)
    if evidence:
        folder = evidence.resolve(strict=True)
        require(folder.is_relative_to(ROOT / "runs") and not folder.is_relative_to(BUNDLES.resolve())
                and not root.resolve().is_relative_to(folder), "expected independent evidence under runs/")
        require((folder / "git-tree").read_text().strip() == source, "stale supplemental evidence")
        phases.run("evidence", lambda: inventory(folder), {}, ["evidence"],
                   lambda: shutil.copytree(folder, root / "evidence", symlinks=True))

    tools = {name: root / "bin" / name for name in binaries}
    tools["python"] = Path(sys.executable)
    if showcase_review:
        from showcase_review import measure

        phases.run("showcase_review", lambda: [checked_tree(), phases.records["evidence"]["inputs_sha256"]],
                   tools, ["review.json"],
                   lambda: atomic_write(root / "review.json", json.dumps(measure(root), allow_nan=False)))
    elif pbr:
        from pbr_bundle import collect as outdoor
        inputs = [p for p in (reference, look) if p]
        require(all(p.resolve().is_relative_to(ROOT / "runs") and
                    not root.resolve().is_relative_to(p.resolve()) and
                    not p.resolve().is_relative_to(root.resolve()) for p in inputs),
                "expected independent reference directories under runs/")
        outputs = ["proof", "legacy", "qa", "reference"] + (["look"] if look else [])
        phases.run("pbr", lambda: [checked_tree(), inventory(Path(".cache/pbr")),
                                   [inventory(p) for p in inputs]], tools, outputs,
                   lambda: outdoor(root, reference, look))
    else:
        script = "verify_robot" if robot else "verify_terrain" if terrain else "bench_capture"
        args = (["--bench", "--clip"] if terrain else []) + ["--bin", root / "bin", "--out", root / "proof"]
        phases.run(script, lambda: [checked_tree(), list(map(str, args))], tools, ["proof", f"{script}.log"],
                   lambda: run_script(root, script, *args))

    rebuild = ["--out", root / "rebuild.json"]
    compilers = {tool: Path(shutil.which(tool)) for tool in ("clang++", "cmake", "ninja")}
    compilers["python"] = Path(sys.executable)
    if strace:
        rebuild.extend(["--strace", strace])
        compilers["strace"] = strace
    phases.run("bench_rebuild", lambda: [checked_tree(), list(map(str, rebuild))], compilers,
               ["rebuild.json", "bench_rebuild.log"], lambda: run_script(root, "bench_rebuild", *rebuild))


def handoff(path, pin=None):
    data, digest = verified_bundle(path, pin)
    require("showcase_review" not in data, "review-only snapshot cannot be handed off")
    commit = data.get("git_head")
    note = ""
    if commit is None and "evidence/commit" in data["files"]:
        commit = (path.parent / "evidence/commit").read_text().strip()
        require(re.fullmatch("[0-9a-f]{40}", commit) and
                subprocess.check_output(["git", "rev-parse", "--verify", commit + "^{tree}"],
                                        cwd=ROOT, text=True).strip() == data["git_tree"],
                "legacy evidence commit does not match the reviewed tree")
        note = " (legacy bundle, matched evidence commit)"
    elif commit is None:
        # Legacy bundles have only the exported tree. Never substitute an unrelated checkout.
        history = subprocess.check_output(["git", "log", "--all", "--format=%H %T"],
                                          cwd=ROOT, text=True).splitlines()
        matches = {line.split()[0] for line in history if line.endswith(" " + data["git_tree"])}
        require(len(matches) == 1, "legacy bundle has no unique matching Git commit")
        commit = matches.pop()
        note = " (legacy bundle, matched by tree)"
    else:
        if (ROOT / ".git").exists():
            committed = subprocess.check_output(["git", "rev-parse", "--verify", commit + "^{tree}"],
                                                cwd=ROOT, text=True).strip()
            require(committed == data["git_head_tree"], "commit tree does not match Git HEAD")
        if data["git_head_tree"] != data["git_tree"]:
            note = " (base commit, reviewed tree includes staged edits)"
    require(re.fullmatch("[0-9a-f]{40}", commit), "expected a full SHA-1 Git commit")
    ctests = sum(data["pbr"]["ctests"].values()) if "pbr" in data else 0
    if "evidence/cpu.json" in data["files"]:
        cpu = read(path.parent / "evidence/cpu.json")
        codes = [cpu["exit_code"], *(cmd["exit"] for cmd in cpu["commands"])]
        require(cpu["status"] == "PASS" and all(type(code) is int and code == 0 for code in codes),
                "failed CPU evidence")
        for preset in cpu["presets"].values():
            cases = preset["passed"]
            require(isinstance(cases, list) and all(isinstance(case, str) and case for case in cases)
                    and len(cases) == len(set(cases)), "invalid CPU test count")
            ctests += len(cases)
    samples = read(path.parent / "rebuild.json")["samples"]
    tests = sum("test_exit" in s for s in samples)
    require(all(type(s.get("test_exit", 0)) is int and s.get("test_exit", 0) == 0 for s in samples),
            "failed rebuild test")
    extra = []
    if "robot" in data:
        metrics = data["metrics"]
        extra.append(f"- Robot at 1080p, minimum {metrics['fps_min']:.1f} FPS, "
                     f"maximum GPU P95 {metrics['gpu_p95_ms']:.3f} ms, "
                     f"maximum sole error {data['robot']['contacts']['peak_mm']:.3f} mm")
        if "evidence/builds/checks.json" in data["files"]:
            checks = read(path.parent / "evidence/builds/checks.json")
            suites = checks["tests"]
            tools = checks["tool_tests"]
            require(checks["status"] == "PASS" and checks["commands"] and
                    all(row["exit"] == 0 for row in checks["commands"]) and
                    set(suites) == {"cpu-only", "debug-asan", "debug-tsan", "release"} and
                    all("sim.robot" in tests and len(set(tests)) == len(tests)
                        for tests in suites.values()) and "editor.robot_import" in suites["release"]
                    and "test_all_four_taps_have_to_pass" in tools, "incomplete build checks")
            extra.append(f"- Main builds {sum(map(len, suites.values()))} CTest cases and "
                         f"{len(tools)} tool tests, separate from the CPU verification above")
    return "\n".join([
        "## Acceptance handoff", "",
        f"- Git HEAD `{commit}`{note}",
        f"- Git tree `{data['git_tree']}`",
        f"- Bundle SHA-256 `{digest}`",
        f"- Files verified {len(data['files'])}",
        f"- Tests verified {len(NEGATIVES)} negative controls, {tests} rebuild tests, {ctests} CTest cases",
        *extra,
        "- Verification **PASS**",
    ])


def compare(old, new):
    a, b = verify(old), verify(new)

    def changes(left, right):
        return {name: [left.get(name), right.get(name)] for name in sorted(left.keys() | right.keys())
                if left.get(name) != right.get(name)}

    hashes = changes(a["files"], b["files"])
    pixels = {name: changed_pixels(old.parent / name, new.parent / name)
              for name, pair in hashes.items() if name.endswith(".png") and all(pair)}
    # Keep path-level details for changed assets. Timing logs vary on every run.
    sample = sorted(hashes, key=lambda name: (name.endswith(".json"), name))[:10]
    return {"git_tree": [a["git_tree"], b["git_tree"]],
            "binaries": changes(a["binaries_sha256"], b["binaries_sha256"]),
            "revisions": changes(a["revisions"], b["revisions"]),
            "metrics": changes(a["metrics"], b["metrics"]),
            "changed_files": len(hashes), "hash_sample": {k: hashes[k] for k in sample},
            "changed_pixels": pixels}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--label", help="new directory name under runs/bundles")
    modes.add_argument("--verify", type=Path, metavar="BUNDLE.JSON")
    modes.add_argument("--handoff", type=Path, metavar="BUNDLE.JSON",
                       help="verify and print a Markdown handoff for a frozen bundle")
    modes.add_argument("--compare", type=Path, nargs=2, metavar=("OLD", "NEW"))
    parser.add_argument("--resume", action="store_true", help="reuse intact phases of an unfinished --label")
    parser.add_argument("--sha256", help="require the reviewer's external manifest pin")
    scenes = parser.add_mutually_exclusive_group()
    scenes.add_argument("--pbr", action="store_true", help="measure the scanned outdoor scene")
    scenes.add_argument("--terrain", action="store_true", help="use the hill and lake proof")
    scenes.add_argument("--robot", action="store_true", help="use native unit-07 editor and lake gameplay")
    scenes.add_argument("--showcase-review", action="store_true",
                        help="freeze native tour and benchmark evidence for review only, including failed launches")
    parser.add_argument("--reference", type=Path, help="existing render_reference.py output under runs")
    parser.add_argument("--look-references", type=Path, help="local-only PNG/JPEG folder under runs")
    parser.add_argument("--evidence", type=Path, help="additional run directory with a git-tree file")
    parser.add_argument("--strace", type=Path, help="trace CPU device access during the rebuild proof")
    args = parser.parse_args()
    if args.sha256 is not None and not (args.verify or args.handoff):
        parser.error("--sha256 requires --verify or --handoff")
    if args.showcase_review and not (args.label and args.evidence):
        parser.error("--showcase-review requires --label and --evidence")
    if args.resume and not args.label:
        parser.error("--resume requires --label")
    if not args.label and (args.terrain or args.robot or args.evidence or args.strace):
        parser.error("--terrain, --robot, --evidence and --strace require --label")
    if (args.pbr and not args.label) or ((args.reference or args.look_references) and not args.pbr):
        parser.error("use --label NAME --pbr with optional --reference and --look-references")
    if args.handoff:
        print(handoff(args.handoff, args.sha256))
        return
    if args.compare:
        result = compare(*args.compare)
    else:
        if args.label is not None:
            os.chdir(ROOT)
        path = args.verify or create(args.label, args.pbr, args.reference, args.look_references,
                                     terrain=args.terrain, evidence=args.evidence, strace=args.strace,
                                     resume=args.resume, robot=args.robot, showcase_review=args.showcase_review)
        data, digest = verified_bundle(path, args.sha256)
        result = {"bundle": os.path.relpath(path), "sha256": digest, "file_count": len(data["files"]),
                  "metrics": data["metrics"], "changed_rgb_pixels": data["changed_rgb_pixels"]}
        if "showcase_review" in data:
            print(json.dumps({"status": "REVIEW_ONLY", **result,
                              "failed_launches": data["showcase_review"]["failed_launches"]}, indent=2))
            return
        for kind in ("pbr", "terrain", "robot"):
            if kind in data:
                result[kind] = data[kind]
    print(json.dumps({"status": "PASS", **result}, indent=2))
    print("acceptance_bundle PASS", file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, TypeError, KeyError, AttributeError, OverflowError,
            subprocess.CalledProcessError) as error:
        print(json.dumps({"status": "FAIL", "error": str(error)}))
        print(f"acceptance_bundle FAIL: {error}", file=sys.stderr)
        sys.exit(error.returncode if isinstance(error, subprocess.CalledProcessError) else 2)
