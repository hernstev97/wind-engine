#!/usr/bin/env python3
"""Explicit Poly Haven API fetch, license gate, offline mesh and material cook."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from urllib.request import Request, urlopen

import numpy as np
from PIL import Image

from setup_deps import ROOT, require, sha256

MANIFEST = Path("assets/pbr/manifest.json")
LOCK = MANIFEST.with_name("package.lock.json")
CACHE = Path(".cache/pbr")
SOURCE = CACHE / "source"
PACK = CACHE / "pack"
SIZE = 4096
MIPS = SIZE.bit_length()
MAP_BYTES = sum(4 * (SIZE >> i)**2 for i in range(MIPS))


def request(url):
    response = urlopen(Request(url, headers={"User-Agent": "WindEngine/0.1 (PBR calibration)"}), timeout=120)
    require(response.url.startswith("https://"), "insecure redirect")
    return response


def fetch(asset, offline):
    key = asset["id"]
    require(key in ("boulder_01", "stony_dirt_path") and asset["license"] == "CC0-1.0" and
            asset["source_url"] == f"https://polyhaven.com/a/{key}", "missing CC0 provenance")
    print(f"Powered by Poly Haven | {key} | CC0-1.0 | {asset['source_url']}", flush=True)
    links = None
    for item in asset["files"]:
        path = SOURCE / item["path"]
        require(not path.is_symlink() and path.resolve().is_relative_to(SOURCE.resolve()),
                f"{key}: unsafe source path")
        if not offline and not path.exists():
            if links is None:
                with request(f"https://api.polyhaven.com/files/{key}") as response:
                    gltf = json.load(response)["gltf"]["4k"]["gltf"]
                    links = {f"{key}_4k.gltf": gltf, **gltf["include"]}
            api = links[item["path"]]
            require(api["url"] == item["source_url"] and api["size"] == item["bytes"] and
                    api["url"].startswith("https://dl.polyhaven.org/file/ph-assets/"),
                    f"{key}: API changed, review pins")
            with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
                pending = Path(tmp) / "download"
                with request(api["url"]) as response, pending.open("xb") as file:
                    while block := response.read(1024 * 1024):
                        require(file.tell() + len(block) <= item["bytes"], "oversized download")
                        file.write(block)
                require(sha256(pending) == item["sha256"], f"{key}: bad download {path.name}")
                pending.replace(path)
        require(path.is_file() and path.stat().st_size == item["bytes"] and sha256(path) == item["sha256"],
                f"{key}: missing or corrupt {path.name}")


def texture(key, slot):
    with Image.open(SOURCE / f"textures/{key}_{slot}_4k.jpg") as image:
        require(image.size == (SIZE, SIZE) and image.format == "JPEG" and image.mode == "RGB",
                f"{key}: expected a 4096-square RGB map")
        return np.asarray(image)


def bake(key, prefix, stage):
    # SRGB image alpha stays linear. Generate color mipmaps in linear light.
    arm = texture(key, "arm")
    values = np.arange(256, dtype=np.float32) / 255
    linear = np.where(values <= .04045, values / 12.92, ((values + .055) / 1.055)**2.4)
    hashes = {}
    for kind, slot, alpha in [("color", "diff", 1), ("normal", "nor_gl", 0)]:
        path = stage / f"{prefix}-{kind}.rgba"
        # Keep a lossless, inspectable 4K intermediate with the linear scalar
        # channel in alpha. The byte-exact mip chain is the GPU upload cache.
        png = path.with_suffix(".png")
        Image.fromarray(np.dstack((texture(key, slot), arm[:, :, alpha]))).save(png, compress_level=1)
        with Image.open(png) as image:
            level = np.asarray(image)
        with path.open("xb") as file:
            for index in range(MIPS):
                level.tofile(file)
                if index + 1 == MIPS:
                    break
                half = level.shape[0] // 2
                dst = np.empty((half, half, 4), dtype=np.uint8)
                for c in range(4):
                    plane = level[:, :, c]
                    color = kind == "color" and c < 3
                    array = linear[plane] if color else plane.astype(np.float32)
                    v = (array[::2, ::2] + array[1::2, ::2] + array[::2, 1::2] + array[1::2, 1::2]) * .25
                    if color:
                        v = np.where(v <= .0031308, v * 12.92, 1.055 * v**(1 / 2.4) - .055) * 255
                    dst[:, :, c] = np.rint(v).astype(np.uint8)
                level = dst
        require(path.stat().st_size == MAP_BYTES, "incomplete mip chain")
        hashes[path.name] = sha256(path)
    return hashes


def check_pack(pack):
    document = pack / "package.json"
    require(not pack.is_symlink() and not document.is_symlink() and sha256(document) == sha256(LOCK),
            "derived package differs from the reviewed cook")
    info = json.loads(document.read_text())
    require(info["schema"] == 1 and info["manifest_sha256"] == sha256(MANIFEST) and
            info["resolution"] == SIZE and info["mips"] == MIPS and info["material_slot"] == 0 and
            info["triangles"] == 66122 and info["validated_corners"] == 198366 and
            sha256(pack / "rock.mesh") == info["mesh_sha256"], "stale mesh package")
    for name in ("rock-color", "rock-normal", "ground-color", "ground-normal"):
        path = pack / f"{name}.rgba"
        require(not path.is_symlink() and path.stat().st_size == MAP_BYTES and
                sha256(path) == info["maps"][path.name], f"bad cooked texture {name}")
        png = path.with_suffix(".png")
        require(not png.is_symlink(), "invalid intermediate")
        with Image.open(png) as image, path.open("rb") as chain:
            require(image.format == "PNG" and image.mode == "RGBA" and image.size == (SIZE, SIZE)
                    and hashlib.sha256(image.tobytes()).digest() ==
                    hashlib.sha256(chain.read(SIZE * SIZE * 4)).digest(),
                    f"4K intermediate and base mip differ: {name}")
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--offline", action="store_true", help="use only previously downloaded inputs")
    parser.add_argument("--verify-only", action="store_true", help="verify sources and package offline")
    args = parser.parse_args()
    os.chdir(ROOT)
    for folder in (CACHE.parent, CACHE, SOURCE, SOURCE / "textures", PACK):
        require(not folder.is_symlink(), f"unsafe cache directory {folder}")
        if not args.verify_only and folder != PACK:
            folder.mkdir(exist_ok=True)
    data = json.loads(MANIFEST.read_text())
    require(data["schema"] == 1 and len(data["assets"]) == 2, "invalid manifest")
    for asset in data["assets"]:
        fetch(asset, args.offline or args.verify_only)
    local = SOURCE / "manifest.json"
    if not local.exists() and not args.verify_only:
        with local.open("xb") as file:
            file.write(MANIFEST.read_bytes())
    require(not local.is_symlink() and sha256(local) == sha256(MANIFEST), "stale license manifest")
    if PACK.exists() or args.verify_only:
        print("Verified 4K PBR package", check_pack(PACK)["mesh_sha256"])
        return
    with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
        stage = Path(tmp) / "cook"
        stage.mkdir()
        proc = subprocess.run([args.bin / "wind_import", SOURCE, stage / "rock.mesh"],
                              stdout=subprocess.PIPE, text=True, check=True)
        report = json.loads(proc.stdout)
        package = {name: report[name] for name in (
            "schema", "asset_id", "manifest_sha256", "mesh_sha256", "axes", "material_slot",
            "meters_min", "meters_max", "normal_map", "tangents", "recovered_tangents",
            "triangles", "validated_corners")}
        print(proc.stdout.strip())
        maps = {**bake("boulder_01", "rock", stage), **bake("stony_dirt_path", "ground", stage)}
        package.update(resolution=SIZE, mips=MIPS, maps=maps)
        (stage / "package.json").write_text(json.dumps(package, indent=2) + "\n")
        check_pack(stage)
        stage.rename(PACK)
    print("Verified 4K PBR package", check_pack(PACK)["mesh_sha256"])


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"PBR setup failed: {exc}", file=sys.stderr)
        sys.exit(exc.returncode if isinstance(exc, subprocess.CalledProcessError) else 2)
