#!/usr/bin/env python3
"""Thirty distinct, linked and exercised private terrain edits in a disposable CPU checkout."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
EDIT = Path("engine/world_core/src/terrain.cpp")
ORIGINAL = "return t * t * (3.0F - 2.0F * t);"
BINARY = Path("build/cpu-only/bin/world_tests")
FORBIDDEN = re.compile(r"/dev/(?:dri|nvidia|kfd)|/vulkan/icd|"
                       r"lib(?:vulkan|SDL|imgui|GL|OpenGL|EGL|cuda|nvidia|drm|OpenCL)")


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(root, *command):
    started = time.perf_counter_ns()
    result = subprocess.run(command, cwd=root, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=600, check=False)
    elapsed = (time.perf_counter_ns() - started) / 1e6
    if result.returncode:
        raise RuntimeError(f"{command} failed ({result.returncode}):\n{result.stdout}")
    return elapsed, result.stdout


def copy_inputs(root):
    paths = subprocess.check_output(
        ["git", "ls-files", "-co", "--exclude-standard", "-z"], cwd=ROOT
    ).decode().split("\0")
    for item in map(Path, filter(None, paths)):
        if item.parts[0] in {"reports", "assets", "docs"} and item != Path("docs/agents/default-robot-spec.json"):
            continue
        (root / item).parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(ROOT / item, root / item)
    deps = json.loads((root / "deps.lock.json").read_text())["dependencies"]
    downloads = Path(".cache/downloads")
    (root / downloads).mkdir(parents=True)
    for key in ["jolt", "json"]:
        archive = downloads / deps[key]["sha256"]
        shutil.copyfile(ROOT / archive, root / archive)


def setup(root, trace):
    commands = [
        ["python3", "scripts/setup_deps.py", "--cpu-only"],
        ["cmake", "--preset", "cpu-only"],
        ["cmake", "--build", "--preset", "cpu-only", "-j", "12"],
        ["ctest", "--preset", "cpu-only", "-j", "4"],
    ]
    info = []
    for command in commands:
        elapsed, output = run(root, *command)
        info.append({"command": " ".join(command), "exit": 0, "ms": elapsed})
        print(info[-1], flush=True)
    installed = sorted(p.name for p in (root / ".cache/deps").iterdir())
    if installed != ["jolt", "json"]:
        raise RuntimeError(f"Unexpected CPU cache contents: {installed}")
    audit = {}
    build = root / "build/cpu-only"
    for name in ("worldctl", "sim_tests", "robot_tests", "world_tests", "nature_tests"):
        binary = build / "bin" / name
        _, listing = run(root, "ldd", binary)
        libs = sorted({Path(line.strip().split()[0]).name for line in listing.splitlines() if line.strip()})
        if any(FORBIDDEN.search(lib) for lib in libs):
            raise RuntimeError(f"Unexpected CPU library: {libs}")
        audit[name] = {"sha256": sha(binary), "ldd": libs}
    trace_summary = None
    if trace:
        log = root / "trace.log"
        run(root, trace, "-f", "-qq", "-e", "trace=%file", "-o", log, "ctest",
            "--preset", "cpu-only", "-R", r"^(world|sim|nature)\.")
        events = log.read_text()
        if FORBIDDEN.search(events) or not all(f"/bin/{name}" in events for name in audit):
            raise RuntimeError("CPU device-access audit failed")
        trace_summary = {"events": len(events.splitlines()), "gpu_accesses": 0,
                         "traced": sorted(audit)}
    return {"setup": info, "cache_contents": installed, "cpu_binaries": audit, "trace": trace_summary}


def benchmark(root, seed):
    source = root / EDIT
    unmodified = source.read_text()
    if unmodified.count(ORIGINAL) != 1:
        raise RuntimeError("Private smooth_weight edit no longer applies")
    rebuild = ("cmake", "--build", "--preset", "cpu-only", "--target", "world_tests")
    print(f'Edit seed {seed}', flush=True)
    samples = []
    binaries = {sha(root / BINARY)}
    for index in range(1, 31):
        # Vary the actual slope, preserving both endpoints. A recorded seed makes edits replayable
        # while avoiding warm compiler-cache hits from a previously measured series.
        coefficient = (index + seed / 1_000_000) / 110
        line = ORIGINAL[:-1] + f" + {coefficient:.9f}F * t * t * (1.0F - t) * (1.0F - t);"
        source.write_text(unmodified.replace(ORIGINAL, line))
        elapsed, log = run(root, *rebuild)
        if "terrain.cpp.o" not in log or "Linking CXX executable" not in log or ".spv" in log:
            raise RuntimeError(f"Expected a private edit and relink only:\n{log}")
        binary = sha(root / BINARY)
        if binary in binaries:
            raise RuntimeError("Unchanged binary from a purported edit")
        binaries.add(binary)
        try:
            run(root, BINARY)
        except RuntimeError as error:
            raise RuntimeError(f"Edit {index}, seed {seed}: {line}") from error
        samples.append({"edit": index, "coefficient": round(coefficient, 9), "ms": elapsed,
                        "source_sha256": sha(source), "binary_sha256": binary, "test_exit": 0})
        print(f"{index:02}  {elapsed:.1f} ms  {binary[:12]}", flush=True)
    p95 = sorted(s["ms"] for s in samples)[math.ceil(0.95 * len(samples)) - 1]
    return {"seed": seed, "command": " ".join(rebuild), "source": str(EDIT),
            "test": str(BINARY), "samples": samples, "nearest_rank_p95_ms": p95,
            "limit_ms_exclusive": 3000}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--strace", type=Path)
    parser.add_argument("--seed", type=int, default=secrets.randbelow(1_000_000))
    args = parser.parse_args()
    if not 0 <= args.seed < 1_000_000:
        parser.error("Seed must be in [0, 1000000)")
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as directory:
        root = Path(directory)
        copy_inputs(root)
        result = setup(root, args.strace.resolve() if args.strace else None)
        result.update(benchmark(root, args.seed))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n")
    print(f"Nearest-rank P95 {result['nearest_rank_p95_ms']:.2f} ms")
    if result["nearest_rank_p95_ms"] >= result["limit_ms_exclusive"]:
        raise SystemExit(4)


if __name__ == "__main__":
    main()
