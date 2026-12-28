#!/usr/bin/env python3
"""Verify Wind's CPU targets, sanitizers, isolation and long-rest physics without a GPU."""

import argparse
import getpass
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

from build_modules import HEADERS, SOURCES, cpu_modules
from setup_deps import ROOT, require, sha256
from wind_sim_probe import FLAGS, SOURCE, TABLES, validate

BUILD = Path("build/verify-cpu")
PRESETS = {"cpu-only": "", "debug-asan": "address,undefined", "debug-tsan": "thread", "release": ""}


def privacy():
    # Include new, not-yet-staged source files. Never follow links outside the checkout.
    files = subprocess.check_output(["git", "ls-files", "-co", "--exclude-standard", "--deduplicate", "-z"])
    names = {getpass.getuser(), Path.home().name,
             subprocess.run(["git", "config", "user.name"], capture_output=True, text=True).stdout.strip()}
    rules = {
        "home": r"(?:/(?:home|Users)/[^\s/]+|[a-z]:[\\/]+Users[\\/]+\S+)",
        "email": r"(?<![\w.+%-])[\w.+%-]+@(?:[\w-]+\.)+[a-z]{2,}\b(?!\()",
        "token": r"\b(?:gh[pousr]_[\w]{20,}|github_pat_\w{20,}|AKIA[A-Z0-9]{16}|sk-[\w-]{20,})"
                 r"|-----BEGIN (?:\w+ )?PRIVATE KEY-----"
                 r"""|(?:password|api[_-]?key|secret|token)["']?\s*[:=]\s*["'][^\s"']{8,}["']""",
    }
    ids = [re.escape(n) for n in names if len(n) >= 3 and n.lower() not in {"root", "user", "runner"}]
    if ids:
        rules["identity"] = r"(?<![\w-])(?:" + "|".join(ids) + r")(?![\w-])"
    patterns = {key: re.compile(value, re.I) for key, value in rules.items()}
    text = binary = 0
    content = hashlib.sha256()
    findings = []
    for name in filter(None, files.split(b"\0")):
        path = Path(os.fsdecode(name))
        raw = os.readlink(name) if path.is_symlink() else path.read_bytes()
        content.update(name + b"\0" + hashlib.sha256(raw).digest())
        if b"\0" in raw:
            binary += 1
            continue
        text += 1
        for number, line in enumerate(raw.decode("utf-8", errors="replace").splitlines(), 1):
            for key, pattern in patterns.items():
                if pattern.search(line):
                    findings.append({"file": str(path), "line": number, "rule": key})
    require(text > 0, "no source files found")
    return {"text_files": text, "binary_skipped": binary, "hits": len(findings),
            "content_sha256": content.hexdigest(),
            "locations": findings[:20]}


def run(report, *args):
    cmd = list(map(str, args))
    start = time.perf_counter()
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            timeout=1800, env=dict(os.environ, SCCACHE_DIR=str(ROOT / ".cache/sccache")))
    elapsed = round(1000 * (time.perf_counter() - start), 2)
    report["commands"].append({"command": shlex.join(cmd), "exit": result.returncode, "ms": elapsed})
    print(f"{report['code']:<22} {cmd[0]}  exit {result.returncode}  {elapsed:.0f} ms", file=sys.stderr)
    if result.returncode:
        print(result.stdout[-3500:].replace(str(ROOT), "."), file=sys.stderr)
        raise ValueError(f"{cmd[0]} failed with exit {result.returncode}")
    return result.stdout


def decay_gate(data):
    require(all(type(value) in (float, int) and math.isfinite(value) for value in data.values()),
            "invalid decay measurement")
    for key in ("baseline_p95_ms", "settled_p95_ms"):
        require(data[key] > 0, f"invalid {key}")
    require(data["active_cells"] == data["cells"] == 12288 and data["quiet_ticks"] >= 3600
            and data["samples"] >= 300, "missing excitation or incomplete rest window")
    require(data["residuals"] == data["subnormals"] == 0, "residual or subnormal spring state")
    ratio = data["settled_p95_ms"] / data["baseline_p95_ms"]
    require(ratio <= 2, f"settled P95 regressed by {ratio:.3f}x")
    return {**data, "ratio": ratio}


def configure_command(name, build):
    importer = "ON" if (ROOT / ".cache/pbr/imported").is_dir() else "OFF"
    return ("cmake", "--preset", name, f"-DWIND_IMPORTER={importer}", "-B", build, "-DWIND_GRAPHICS=OFF", "-DBUILD_TESTING=ON",
            "-DWIND_EXTERNAL_PHYSICS_DIR:PATH=", f"-DWIND_SANITIZER={PRESETS[name]}")


def tool_tests(output):
    cases = re.findall(r"^(test_\w+) \(.+\) \.\.\. ok$", output, re.MULTILINE)
    gates = {"test_parallel_tidy_accounts_for_only_its_own_child",
             "test_resume_reuses_only_unchanged_successes", "test_handoff_uses_frozen_head_and_rejects_tampering",
             "test_occluded_view_then_visible_in_all_views", "test_still_then_motion_only_in_the_target",
             "test_clipped_and_blank_then_readable_label"}
    require(gates <= set(cases) and f"Ran {len(cases)} tests in " in output,
            "missing or skipped offline tool checks")
    return cases


def preset(report, name, jobs):
    build = BUILD / name
    sanitizer = PRESETS[name]
    report["code"] = name + ".configure"
    run(report, *configure_command(name, build))
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    require("WIND_GRAPHICS:BOOL=OFF" in cache and f"WIND_SANITIZER:STRING={sanitizer}" in cache,
            "wrong graphics/sanitizer configuration")
    require("WIND_EXTERNAL_PHYSICS_DIR:PATH=" in cache, "external physics still configured")
    report["code"] = name + ".build"
    run(report, "cmake", "--build", build, "-j", jobs)
    modules = cpu_modules(build)
    # This TU lives outside the engine build graph. Exercise the same archive and sanitizer.
    probe = build / "bin/nature_probe"
    flags = ["-O3", "-DNDEBUG"] if name == "release" else ["-g"]
    if sanitizer:
        flags += [f"-fsanitize={sanitizer}", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all"]
    run(report, "clang++", *FLAGS, *flags, "-fuse-ld=mold", SOURCE,
        modules.binaries["nature_sim"], "-o", probe)
    report["code"] = name + ".links"
    # Also check the probe, vendor archives and any extra outputs in the CPU tree.
    artifacts = sorted(set(modules.binaries.values()) | set(build.rglob("*.a")) |
                       {p for p in (build / "bin").iterdir() if p.is_file()})
    run(report, "python3", "scripts/check_cpu.py", *artifacts)
    report["code"] = name + ".ctest"
    cases = build / "cases.xml"
    cases.unlink(missing_ok=True)
    run(report, "ctest", "--preset", name, "--test-dir", build, "-j", jobs,
        "--test-output-size-passed", "16384", "--output-junit", cases.name)
    tests = ET.parse(cases).findall("testcase")
    passed = {t.get("name"): t.findtext("system-out") for t in tests if t.get("status") == "run"}
    required = {"contracts.headers", "contracts.cpu_links", "contracts.toolchain", "contracts.build_tools",
                "nature.meadow", "world.transactions", "sim.fixed_step"}
    if (ROOT / ".cache/pbr/imported").is_dir():
        required.update({"assets.nature", "assets.import", "assets.proxy"})
    if name == "release":
        required.add("nature.budget")
    if name == "debug-asan":
        required.add("nature.allocations")
    require(len(passed) == len(tests) and required <= passed.keys(), "missing or skipped CPU tests")
    report["presets"][name] = {"passed": sorted(passed), "graphics": False, "sanitizer": sanitizer,
                               "tool_tests": tool_tests(passed["contracts.build_tools"]),
                               "cpu_targets": sorted(modules.binaries), "cpu_units": len(modules.sources),
                               "links_checked": len(artifacts),
                               "binaries_sha256": {p.name: sha256(p) for p in artifacts if p.suffix != ".a"}}
    report["code"] = name + ".probe"
    dump = run(report, probe).strip().split("\n\n")
    for table, block in zip(TABLES, dump, strict=True):
        validate(table, block)
    if name == "release":
        metrics = {k: float(v) for k, v in (pair.split("=") for pair in passed["nature.budget"].split())}
        require(all(math.isfinite(v) for v in metrics.values()) and 0 < metrics["p95_ms"] <= 3
                and metrics["moving"] > 0 and metrics["samples"] == 1000, "invalid active benchmark")
        report["nature_bench"] = metrics
        report["code"] = "DECAY"
        report["decay"] = decay_gate(json.loads(run(report, probe, "--decay")))


def hygiene(report, jobs):
    build = BUILD / "cpu-only"
    modules = cpu_modules(build)
    files = sorted({p.relative_to(ROOT) for root in modules.directories for p in root.rglob("*")
                    if p.suffix in SOURCES | HEADERS} | {SOURCE})
    report["code"] = "FORMAT"
    run(report, "clang-format", "--style=file", "--dry-run", "--Werror", *files)
    report["code"] = "TIDY"
    timings = build / "tidy.json"
    timings.unlink(missing_ok=True)
    result = run(report, "python3", "scripts/tidy.py", "clang-tidy", build, "--cpu-only",
                 "-j", jobs, "--report", timings)
    print(result.rstrip(), file=sys.stderr)
    tidy = json.loads(timings.read_text())
    require(tidy["count"] == len(modules.sources) and tidy["failed"] == 0,
            "incomplete CPU clang-tidy coverage")
    slowest = tidy["slowest"]
    require(len(slowest) == min(5, tidy["count"]) and
            all(row["exit"] == 0 and row["ms"] == row["wall_ms"] and
                all(type(row[k]) in (float, int) and math.isfinite(row[k]) and row[k] > 0
                    for k in ("wall_ms", "cpu_ms")) for row in slowest) and
            slowest == sorted(slowest, key=lambda row: -row["wall_ms"]),
            "incomplete CPU or wall timings")
    run(report, "clang-tidy", "--quiet", "--config-file=.clang-tidy", SOURCE, "--", *FLAGS)
    report["hygiene"] = {"format_files": len(files), "project_tidy": tidy["summary"],
                         "tidy": tidy, "probe_tidy": True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=Path("runs/verify_cpu.json"))
    parser.add_argument("-j", "--jobs", type=int, default=4)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--setup", action="store_true", help="explicitly install pinned CPU dependencies first")
    mode.add_argument("--privacy-only", action="store_true", help="only scan text, no build")
    args = parser.parse_args()
    output = args.out.absolute()
    os.chdir(ROOT)
    start = time.perf_counter()
    report = {"schema": 1, "status": "FAIL", "code": "PRIVACY", "exit_code": 3,
              "scope": "privacy" if args.privacy_only else "full", "commands": [], "presets": {}}
    try:
        require(args.jobs > 0, "jobs must be positive")
        report["privacy"] = privacy()
        require(report["privacy"]["hits"] == 0, "private data in text files")
        if not args.privacy_only:
            report["code"] = "DEPENDENCIES"
            run(report, "python3", "scripts/setup_deps.py", "--cpu-only",
                *([] if args.setup else ["--verify-only"]))
            for name in PRESETS:
                preset(report, name, args.jobs)
            hygiene(report, args.jobs)
        report.update(status="PASS", code="OK", exit_code=0)
    except (OSError, ValueError, TypeError, KeyError, OverflowError, AttributeError,
            ET.ParseError, subprocess.SubprocessError) as error:
        report["error"] = str(error).replace(str(ROOT), ".")
    report["elapsed_ms"] = round((time.perf_counter() - start) * 1000, 2)
    try:
        output.parent.mkdir(exist_ok=True, parents=True)
        output.write_text(json.dumps(report, allow_nan=False) + "\n")
    except OSError as error:
        report.update(status="FAIL", code="OUTPUT", error=str(error), exit_code=2)
    print(json.dumps(report, allow_nan=False))
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
