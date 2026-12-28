#!/usr/bin/env python3
"""Materialize the pinned dependencies. Only explicit setup can use the network."""

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
from urllib.request import urlopen


ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / ".cache"
DEPS = CACHE / "deps"
ARCHIVES = CACHE / "downloads"
NOTICES = ROOT / "THIRD_PARTY_NOTICES.md"
CPU = {"jolt", "json"}
IMPORT = {"fastgltf", "simdjson", "simdutf", "mikktspace", "sha256"}
FULL = CPU | IMPORT | {"sdl", "imgui", "vulkan-headers", "loader", "volk", "vma", "lodepng",
              "slang", "validation"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def tree_digest(root):
    """Cover paths, file contents, executable bits and symlink targets, never mtimes."""
    require(root.is_dir() and not root.is_symlink(), f"missing or unsafe {root.name}")
    digest = hashlib.sha256()
    for path in sorted(root.rglob("*"), key=lambda item: item.parts):
        mode = path.lstat().st_mode
        if stat.S_ISREG(mode):
            entry = ("x" if mode & stat.S_IXUSR else "f") + sha256(path)
        elif stat.S_ISDIR(mode):
            entry = "d"
        elif stat.S_ISLNK(mode):
            target = path.readlink()
            require(not target.is_absolute() and path.resolve(strict=True).is_relative_to(root),
                    f"unsafe symlink in {root.name}")
            entry = "l" + str(target)
        else:
            raise ValueError(f"unexpected file type in {root.name}")
        digest.update(os.fsencode(path.relative_to(root)) + b"\0" + os.fsencode(entry) + b"\0")
    return digest.hexdigest()


def license_files(root, dep):
    result = []
    for pattern in dep["license_files"]:
        require(not Path(pattern).is_absolute() and ".." not in Path(pattern).parts,
                "unsafe license path")
        paths = sorted(root.glob(pattern))
        require(paths and all(p.is_file() and not p.is_symlink() for p in paths),
                f'{dep["name"]}: missing or unsafe {pattern}')
        result.extend(paths)
    return result


def check_tree(path, dep):
    require(tree_digest(path) == dep["tree_sha256"], f'{dep["name"]}: extracted SHA-256 mismatch')
    require(license_files(path, dep), f'{dep["name"]}: no license files')


def get_archive(dep, verify_only):
    path = ARCHIVES / dep["sha256"]
    require(not path.is_symlink(), "unsafe archive path")
    if not path.exists() and not verify_only:
        print(f'Fetching {dep["name"]} {dep["version"]}', flush=True)
        with tempfile.TemporaryDirectory(dir=ARCHIVES) as stage:
            partial = Path(stage) / "download"
            with urlopen(dep["url"], timeout=90) as response, partial.open("xb") as file:
                require(response.url.startswith("https://"), "insecure redirect")
                while block := response.read(1024 * 1024):
                    require(file.tell() + len(block) <= dep["bytes"], "oversized download")
                    file.write(block)
            require(sha256(partial) == dep["sha256"], f'{dep["name"]}: download SHA-256 mismatch')
            partial.replace(path)
    require(path.is_file() and path.stat().st_size == dep["bytes"]
            and sha256(path) == dep["sha256"], f'{dep["name"]}: bad archive {path.name}')
    return path


def extract_validation(archive, stage):
    # Read three named regular files from the .deb without installing or running package scripts.
    data = subprocess.check_output(["ar", "p", archive, "data.tar.xz"])
    library = "libVkLayer_khronos_validation.so"
    manifest = "share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json"
    license_path = "share/doc/vulkan-validationlayers/copyright"
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:xz") as tar:
        for src, dst in [(f"lib/x86_64-linux-gnu/{library}", f"lib/{library}"),
                         (manifest, manifest), (license_path, license_path)]:
            member = tar.getmember(f"./usr/{src}")
            require(member.isfile(), f"invalid layer package entry {src}")
            content = tar.extractfile(member).read()
            if src == manifest:
                # The loader resolves a relative library path from the manifest directory.
                content = content.replace(f'"{library}"'.encode(), f'"../../../lib/{library}"'.encode())
                require(json.loads(content)["layer"]["library_path"] == f"../../../lib/{library}",
                        "unexpected Vulkan layer manifest")
            target = stage / dst
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(content)


def install(key, dep, archive):
    with tempfile.TemporaryDirectory(dir=DEPS) as stage:
        tree = Path(stage) / "tree"
        tree.mkdir()
        if key == "validation":
            extract_validation(archive, tree)
        else:
            with tarfile.open(archive, "r:gz") as tar:
                tar.extractall(tree, filter="data")
            if key != "slang":
                (tree,) = tree.iterdir()  # GitHub commit archives have a single root.
        check_tree(tree, dep)
        tree.rename(DEPS / key)


def notice_index(deps):
    lines = [
        "# Third-party notices", "",
        "Generated from [deps.lock.json](deps.lock.json) by `scripts/setup_deps.py --write-notices`.",
        "The archive and extracted tree hashes in the lock cover the upstream license files.",
        "Paths below are relative to each dependency under `.cache/deps/`.", "",
        "| Dependency | Release | License | Upstream notice |",
        "| --- | --- | --- | --- |",
    ]
    for key, dep in deps.items():
        upstream = f'{dep["repository"]}/tree/{dep["commit"]}'
        lines.append(f'| [{dep["name"]}]({upstream}) | {dep["version"]} | {dep["license"]} '
                     f'| `{key}/{dep["license_files"][0]}` |')
    lines.extend(["", "Keep all applicable copyright and license texts with redistributions.",
                  "Run `python3 scripts/setup_deps.py --package-notices` to collect the unmodified",
                  "notices listed in the lock under `out/third-party/`. See the",
                  "[dependency guide](docs/agents/dependencies.md) for scope and prerequisites.", ""])
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu-only", action="store_true", help="only Jolt and nlohmann/json")
    parser.add_argument("--with-importer", action="store_true", help="include CPU glTF and hashing dependencies")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check-ready", action="store_true", help="check installed trees offline")
    modes.add_argument("--verify-only", action="store_true", help="also verify archives offline")
    modes.add_argument("--write-notices", action="store_true", help="regenerate the index offline")
    modes.add_argument("--package-notices", action="store_true", help="collect licenses offline")
    args = parser.parse_args()
    require(sys.version_info >= (3, 12), "Python 3.12 or newer is required")
    require(not (args.cpu_only and (args.write_notices or args.package_notices)),
            "notice generation needs all dependencies")
    lock = json.loads((ROOT / "deps.lock.json").read_text(encoding="utf-8"))
    require(lock["schema"] == 1, "unsupported dependency lock")
    deps = lock["dependencies"]
    require(deps.keys() == FULL, "unexpected dependency set")
    require(not NOTICES.is_symlink(), "unsafe notice index")
    setup = not (args.check_ready or args.verify_only or args.write_notices or args.package_notices)
    for folder in (CACHE, ARCHIVES, DEPS):
        require(not folder.is_symlink(), f"unsafe cache directory {folder.name}")
        if setup:
            folder.mkdir(exist_ok=True)
    for key, dep in deps.items():
        require(re.fullmatch(r"[0-9a-f]{40}", dep["commit"])
                and re.fullmatch(r"[0-9a-f]{64}", dep["sha256"])
                and re.fullmatch(r"[0-9a-f]{64}", dep["tree_sha256"])
                and dep["url"].startswith("https://"), f"invalid dependency pin for {key}")
        if args.cpu_only and key not in CPU and not (args.with_importer and key in IMPORT):
            continue
        tree = DEPS / key
        if not args.check_ready:
            archive = get_archive(dep, not setup)
        if setup and not tree.exists():
            install(key, dep, archive)
        else:
            check_tree(tree, dep)
    index = notice_index(deps)
    if args.write_notices:
        NOTICES.write_text(index, encoding="utf-8")
    else:
        require(NOTICES.read_text(encoding="utf-8") == index, "stale THIRD_PARTY_NOTICES.md")
    if args.package_notices:
        output = ROOT / "out" / "third-party"
        require(not output.parent.is_symlink(), "unsafe packaging directory")
        output.mkdir(parents=True, exist_ok=False)
        shutil.copyfile(NOTICES, output / NOTICES.name)
        for key, dep in deps.items():
            for source in license_files(DEPS / key, dep):
                target = output / source.relative_to(DEPS)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
    print("Verified dependency trees and notice index.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, tarfile.TarError, subprocess.CalledProcessError) as error:
        sys.exit(f"Dependency setup failed: {error}. See docs/agents/dependencies.md")
