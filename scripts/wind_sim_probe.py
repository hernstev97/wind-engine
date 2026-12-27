#!/usr/bin/env python3
"""Sample the real CPU nature_sim, draw field/front/bridge charts and verify saved pairs."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

import nature_charts
from setup_deps import ROOT, require, sha256

SOURCE = Path("scripts/nature_probe.cpp")
NATURE = Path("engine/nature_sim")
FLAGS = ("-std=c++20 -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow "
         "-Wnon-virtual-dtor -fno-fast-math -ffp-contract=off -fno-associative-math "
         "-Iengine/nature_sim/include").split()
TABLES = {
    "field": ("x_m,y_m,wind_m_s,bend_m,depth_m", 96 * 48, nature_charts.field),
    "front": ("time_s,distance_m,turn_deg", 61 * 81, nature_charts.front),
    "bridge": ("plank,position_m,force_n,sag_mm,stress_mpa,strength_mpa,broken", 6, nature_charts.bridge),
}


def build_probe():
    """Standalone, no graphics/dependency setup. Reuse only matching sources and compiler."""
    sources = [ROOT / SOURCE, *sorted((ROOT / NATURE / "src").glob("*.cpp"))]
    # Keep a first chart inexpensive. verify_cpu links the measured Release build separately.
    flags = [*FLAGS, "-O1"]
    key = hashlib.sha256(subprocess.check_output(["clang++", "--version"]))
    key.update(str(flags).encode())
    for path in [*sources, *sorted((ROOT / NATURE).rglob("*.hpp"))]:
        key.update(path.relative_to(ROOT).as_posix().encode() + b"\0" + path.read_bytes())
    folder = ROOT / "build/wind-probe"
    binary = folder / key.hexdigest()
    if not binary.exists():
        folder.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=folder) as temp:
            def compile_unit(path):
                obj = Path(temp) / (path.stem + ".o")
                subprocess.run(["clang++", *flags, "-c", path, "-o", obj], cwd=ROOT, check=True)
                return obj

            with ThreadPoolExecutor(max_workers=5) as pool:
                objects = list(pool.map(compile_unit, sources))
            exe = Path(temp) / "probe"
            subprocess.run(["clang++", "-fuse-ld=mold", *objects, "-o", exe], cwd=ROOT, check=True)
            exe.replace(binary)
    return binary


def validate(name, text):
    header, count, _ = TABLES[name]
    lines = text.splitlines()
    require(len(lines) == count + 1 and lines[0] == header, f"{name}: incomplete CSV or header")
    rows = [list(map(float, r)) for r in csv.reader(lines[1:])]
    require(all(len(r) == len(header.split(",")) and all(map(math.isfinite, r)) for r in rows),
            f"{name}: invalid or non-finite data")
    if name == "field":
        for i, (x, y, speed, bend, depth) in enumerate(rows):
            require(x == (i % 96 * 10 + 5) / 100 and y == (i // 96 * 10 + 5) / 100
                    and 0 < speed < 5 and 0 < bend < .27 and 0 <= depth < .15,
                    f"field: invalid cell {i}")
        require(min(r[2] for r in rows) < 1.5 and max(r[2] for r in rows) > 4
                and max(r[3] for r in rows) > .25 and 80 < sum(r[4] > 0 for r in rows) < 120
                and .12 < max(r[4] for r in rows) < .13, "field: missing gust, bend or imprint")
    elif name == "front":
        for i, (t, x, turn) in enumerate(rows):
            require(t == (i // 81) / 10 and x == (i % 81) / 8 and 0 <= turn <= 90
                    and (i < 81 or turn >= rows[i - 81][2]), f"front: invalid sample {i}")
        for i in range(81):
            line = rows[i::81]
            target = .8 + .4 * line[0][1]
            crossing = next((t for t, _, turn in line if turn >= 45), -1)
            require(line[0][2] == 0 and line[-1][2] == 90 and abs(crossing - target) < .101,
                    f"front: missing or mistimed turn at station {i}")
    else:
        for i, (plank, pos, load, sag, stress, limit, broken) in enumerate(rows, 1):
            # Independent point-load checks on the two-metre rectangular beam.
            moment = load * pos * (2 - pos) / 2
            d = min(pos, 2 - pos)
            inertia = .2 * .04**3 / 12
            require(plank == i and 0 < pos < 2 and 0 < load <= 2500 and limit == 18
                    and math.isclose(stress, moment * .02 / inertia / 1e6, rel_tol=1e-7)
                    and math.isclose(sag, 1000 * load * d * (3 - d*d) / (12 * 1e10 * inertia),
                                     rel_tol=1e-7)
                    and broken == (stress >= limit) == (i == 6), f"bridge: invalid response {i}")
    return rows


def generate(binary, out):
    start = time.perf_counter()
    dump = subprocess.check_output([binary], text=True, timeout=5).strip().split("\n\n")
    sampled = time.perf_counter()
    require(len(dump) == len(TABLES), "incomplete probe")
    outputs = {}
    for (name, (_, _, draw)), text in zip(TABLES.items(), dump):
        rows = validate(name, text)
        outputs[out / f"{name}.csv"] = text + "\n"
        outputs[out / f"{name}.svg"] = draw(rows)
    encoded = time.perf_counter()
    out.mkdir(parents=True, exist_ok=True)
    changed = {}
    for path, content in outputs.items():
        # Compare freshly sampled bytes before dirtying unchanged files on a busy build volume.
        data = content.encode()
        require(not path.is_symlink(), f"unexpected link: {path.name}")
        if not path.exists() or path.read_bytes() != data:
            changed[path] = data
    if changed:
        with tempfile.TemporaryDirectory(dir=out) as stage:
            for path, data in changed.items():
                (Path(stage) / path.name).write_bytes(data)
            for path in changed:
                (Path(stage) / path.name).replace(path)
    return {"sample_ms": 1000 * (sampled - start), "encode_ms": 1000 * (encoded - sampled),
            "fs_ms": 1000 * (time.perf_counter() - encoded), "files_written": len(changed)}


def verify(folder):
    result = {}
    for name, (_, _, draw) in TABLES.items():
        rows = validate(name, (folder / f"{name}.csv").read_text())
        svg = (folder / f"{name}.svg").read_text()
        root = ET.fromstring(svg)
        require(root.tag == "{http://www.w3.org/2000/svg}svg" and len(root) > 10
                and svg == draw(rows), f"{name}: stale or incomplete SVG")
        result[name] = len(rows)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--out", type=Path, default=Path("runs/wind-sim"))
    mode.add_argument("--check", type=Path, help="verify an existing set without rewriting it")
    args = parser.parse_args()
    start = time.perf_counter()
    report = {"schema": 1, "status": "FAIL", "exit_code": 3}
    try:
        if not args.check:
            binary = build_probe()
            report["binary_sha256"] = sha256(binary)
        ready = time.perf_counter()
        if not args.check:
            report.update(generate(binary, args.out))
        readback = time.perf_counter()
        folder = args.check or args.out
        rows = verify(folder)
        report["files_sha256"] = {name: sha256(folder / name) for table in TABLES
                                  for name in (f"{table}.svg", f"{table}.csv")}
        end = time.perf_counter()
        report.update(rows=rows, build_ms=(ready - start) * 1000, readback_ms=(end - readback) * 1000,
                      probe_ms=(end - ready) * 1000,
                      elapsed_ms=(end - start) * 1000)
        if report["elapsed_ms"] >= 2000:
            report.update(exit_code=4, error="build and diagnostics exceeded 2 s")
        else:
            report.update(status="PASS", exit_code=0)
    except (OSError, ValueError, ET.ParseError, subprocess.SubprocessError) as error:
        report["error"] = str(error).replace(str(ROOT), ".")
    print(json.dumps(report, allow_nan=False))
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
