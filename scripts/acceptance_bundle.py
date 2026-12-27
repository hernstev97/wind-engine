#!/usr/bin/env python3
"""Run the Phase 0 benchmarks once, freeze their evidence, verify or compare snapshots."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

from setup_deps import ROOT, require, sha256

BUNDLES = Path("runs/bundles")
MANIFEST = "bundle.json"
SEAL = "bundle.sha256"


def read(path):
    return json.loads(path.read_text())


def tree():
    # Allow a fully staged review before commit. No unrecorded source inputs.
    status = subprocess.check_output(["git", "status", "--porcelain", "--no-renames",
                                      "--untracked-files=all", "-z"]).split(b"\0")
    require(all(line[1:2] == b" " for line in status if line), "stage all changes before freezing")
    return subprocess.check_output(["git", "write-tree"], text=True).strip()


def inventory(root):
    files = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        require(not path.is_symlink(), f"unexpected symlink: {name}")
        if path.is_dir() or name in (MANIFEST, SEAL):
            continue
        require(path.is_file(), f"not a regular file: {name}")
        files[name] = sha256(path)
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


def summary(root, files):
    proof = root / "proof"
    feedback = read(proof / "feedback.json")
    checks = read(proof / "checks.json")
    capture = read(proof / "capture.json")
    binaries = {name[4:]: digest for name, digest in files.items() if name.startswith("bin/")}
    require(checks["binaries"] == capture["binaries_sha256"] and
            all(binaries[name] == checks["binaries"][name]
                for name in ("rendercheck", "wind_editor", "worldctl")), "stale capture binaries")
    for code, expected in (("SYNC_HAZARD", 3), ("VALIDATION_MISSING", 5), ("INACTIVE_MOTION", 3),
                           ("GPU_BUSY", 5), ("VRAM_CAP", 4)):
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
    return result


def verify(path, pin=None):
    root = path.parent
    require(path.name == MANIFEST and path.is_file() and (root / SEAL).is_file()
            and not path.is_symlink() and not (root / SEAL).is_symlink(),
            "expected regular bundle.json and bundle.sha256")
    digest = sha256(path)
    require(digest == (root / SEAL).read_text().strip() and (pin is None or digest == pin),
            "bundle.json SHA-256 mismatch")
    data = read(path)
    require(data["schema"] == 1 and re.fullmatch("[0-9a-f]{40}(?:[0-9a-f]{24})?", data["git_tree"]),
            "invalid schema or tree")
    files = inventory(root)
    for name in sorted(files.keys() | data["files"].keys()):
        require(name in files and files[name] == data["files"].get(name), f"SHA-256 mismatch: {name}")
    for key, value in summary(root, files).items():
        require(data[key] == value, f"inconsistent {key}")
    return data


def create(label, pbr=False, reference=None, look=None):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*", label), "invalid label")
    source = tree()
    root = BUNDLES / label
    require(BUNDLES.resolve() == ROOT / BUNDLES, "unsafe bundles directory")
    root.mkdir(parents=True, exist_ok=False)
    # Run the copied tools so later links in the build tree cannot swap them mid-run.
    subprocess.run(["cmake", "--build", "--preset", "release", "-j", "12"],
                   stdout=sys.stderr, check=True)
    shutil.copytree("build/release/bin", root / "bin", symlinks=True)
    require(all(p.is_file() and not p.is_symlink() for p in (root / "bin").iterdir()),
            "expected regular release binaries")
    if pbr:
        from pbr_bundle import collect
        collect(root, reference, look)
    else:
        subprocess.run([sys.executable, "-B", "scripts/bench_capture.py", "--bin", root / "bin",
                        "--out", root / "proof"],
                       stdout=sys.stderr, check=True)
    subprocess.run([sys.executable, "-B", "scripts/bench_rebuild.py", "--out", root / "rebuild.json"],
                   stdout=sys.stderr, check=True)
    require(source == tree(), "source changed during run")
    files = inventory(root)
    data = {"schema": 1, "git_tree": source, **summary(root, files), "files": files}
    path = root / MANIFEST
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")
    (root / SEAL).write_text(sha256(path) + "\n")
    for item in root.rglob("*"):
        item.chmod(item.stat().st_mode & 0o555)
    root.chmod(root.stat().st_mode & 0o555)
    return path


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
    modes.add_argument("--compare", type=Path, nargs=2, metavar=("OLD", "NEW"))
    parser.add_argument("--sha256", help="require the reviewer's external manifest pin")
    parser.add_argument("--pbr", action="store_true", help="measure the scanned outdoor scene")
    parser.add_argument("--reference", type=Path, help="existing render_reference.py output under runs")
    parser.add_argument("--look-references", type=Path, help="local-only PNG/JPEG folder under runs")
    args = parser.parse_args()
    if args.sha256 and not args.verify:
        parser.error("--sha256 requires --verify")
    if (args.pbr and not args.label) or ((args.reference or args.look_references) and not args.pbr):
        parser.error("use --label NAME --pbr with optional --reference and --look-references")
    if args.compare:
        result = compare(*args.compare)
    else:
        if args.label is not None:
            os.chdir(ROOT)
        path = args.verify or create(args.label, args.pbr, args.reference, args.look_references)
        data = verify(path, args.sha256)
        result = {"bundle": os.path.relpath(path), "sha256": sha256(path), "file_count": len(data["files"]),
                  "metrics": data["metrics"], "changed_rgb_pixels": data["changed_rgb_pixels"]}
        if "pbr" in data:
            result["pbr"] = data["pbr"]
    print(json.dumps({"status": "PASS", **result}, indent=2))
    print("acceptance_bundle PASS", file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, KeyError, AttributeError, OverflowError,
            subprocess.CalledProcessError) as error:
        print(json.dumps({"status": "FAIL", "error": str(error)}))
        print(f"acceptance_bundle FAIL: {error}", file=sys.stderr)
        sys.exit(error.returncode if isinstance(error, subprocess.CalledProcessError) else 2)
