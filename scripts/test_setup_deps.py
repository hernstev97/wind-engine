#!/usr/bin/env python3
"""Exercise real archived dependencies offline, including corrupted cache entries."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / ".cache"
SCRIPT = Path("scripts/setup_deps.py")


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(root, *args, error=None):
    command = [sys.executable, SCRIPT, *args]
    proc = subprocess.run(command, cwd=root, capture_output=True, text=True, timeout=60, check=False)
    if error is None:
        check(proc.returncode == 0, proc.stderr)
    else:
        check(proc.returncode == 1 and error in proc.stderr, f"expected {error}, got {proc}")


def test_cpu_cache(root, deps):
    # Work in a private copy. A second configure, setup or test can still use the real tree.
    (root / SCRIPT.parent).mkdir()
    for path in (SCRIPT, "deps.lock.json", "THIRD_PARTY_NOTICES.md"):
        shutil.copyfile(ROOT / path, root / path)
    cache = root / ".cache"
    run(root, "--cpu-only", "--check-ready", error="missing or unsafe jolt")
    check(not cache.exists(), "configure check wrote into an empty cache")
    archives = cache / "downloads"
    archives.mkdir(parents=True)
    for key in ("jolt", "json"):
        digest = deps[key]["sha256"]
        shutil.copyfile(CACHE / "downloads" / digest, archives / digest)
    archive = archives / deps["jolt"]["sha256"]
    with archive.open("r+b") as stream:
        first = stream.read(1)
        stream.seek(0)
        stream.write(bytes([first[0] ^ 1]))
    run(root, "--cpu-only", error="bad archive")
    check(not (cache / "deps/jolt").exists(), "damaged archive was extracted")
    with archive.open("r+b") as stream:
        stream.write(first)
    run(root, "--cpu-only")
    run(root, "--cpu-only", "--verify-only")
    check({d.name for d in (cache / "deps").iterdir()} == {"jolt", "json"},
          "CPU setup installed a graphics dependency")
    source = cache / "deps/jolt/Jolt/Jolt.h"
    original = source.read_bytes()
    source.write_bytes(original + b"\n")
    run(root, "--cpu-only", "--check-ready", error="extracted SHA-256 mismatch")
    source.unlink()
    replacement = root / "replica"
    replacement.write_bytes(original)
    source.symlink_to(os.path.relpath(replacement, source.parent))
    run(root, "--cpu-only", "--check-ready", error="unsafe symlink")
    source.unlink()
    source.write_bytes(original)
    archive.unlink()
    archive.symlink_to(CACHE / "downloads" / archive.name)
    run(root, "--cpu-only", "--verify-only", error="unsafe archive path")
    archive.unlink()
    run(root, "--cpu-only", "--check-ready")
    run(root, "--cpu-only", "--verify-only", error="bad archive")
    check(not archive.exists(), "offline verification fetched a missing archive")
    (root / "THIRD_PARTY_NOTICES.md").write_bytes(b"")
    run(root, "--cpu-only", "--check-ready", error="stale THIRD_PARTY_NOTICES.md")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu-only", action="store_true")
    parser.add_argument("--with-importer", action="store_true")
    args = parser.parse_args()
    run(ROOT, "--verify-only", *(["--cpu-only"] if args.cpu_only else []),
        *(["--with-importer"] if args.with_importer else []))
    deps = json.loads((ROOT / "deps.lock.json").read_text(encoding="utf-8"))["dependencies"]
    with tempfile.TemporaryDirectory(dir=CACHE) as root:
        test_cpu_cache(Path(root), deps)
    if not args.cpu_only:
        check(os.access(CACHE / "deps/slang/bin/slangc", os.X_OK), "slangc is not executable")
        layer = CACHE / "deps/validation"
        manifest = layer / "share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json"
        info = json.loads(manifest.read_text(encoding="utf-8"))["layer"]
        library = (manifest.parent / info["library_path"]).resolve(strict=True)
        check(info["name"] == "VK_LAYER_KHRONOS_validation"
              and library == layer / "lib/libVkLayer_khronos_validation.so",
              "validation manifest does not reference the local library")
    print("Dependency verification, offline CPU install and tamper checks passed.")


if __name__ == "__main__":
    main()
