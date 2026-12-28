#!/usr/bin/env python3
"""Explicit Poly Haven API fetch, license gate, offline mesh and material cook."""
import argparse
import hashlib
import json
import os
import re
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
NATURE = CACHE / "nature-source"
IMPORTED = CACHE / "imported"
NATURE_LOCK = MANIFEST.with_name("nature.lock.json")
LEGACY = "73bf8917bee44b2a39016d481fbcec21b864ed6ca15bd8f4c2244182049a070b"
LEGACY_LOCK = "cc2dd7ffc5746ebe3dc12d8d022907187231dd10ea9b4e39d6c9d5212dbf4db0"
SIZE = 4096
MIPS = SIZE.bit_length()
MAP_BYTES = sum(4 * (SIZE >> i)**2 for i in range(MIPS))


def request(url):
    response = urlopen(Request(url, headers={"User-Agent": "WindEngine/0.1 (PBR calibration)"}), timeout=120)
    require(response.url.startswith("https://"), "insecure redirect")
    return response


def links_for(key, kind):
    with request(f"https://api.polyhaven.com/files/{key}") as response:
        files = json.load(response)
    if kind == "surface":
        return {f"textures/{key}_{slot}_4k.jpg": files[field]["4k"]["jpg"]
                for slot, field in (("arm", "arm"), ("diff", "Diffuse"),
                                    ("nor_gl", "nor_gl"), ("disp", "Displacement"))}
    gltf = files["gltf"]["4k"]["gltf"]
    return {f"{key}_4k.gltf": gltf, **gltf["include"]}


def fetch(asset, offline, source=SOURCE, catalog=None):
    key = asset["id"]
    kind = asset["kind"]
    require(re.fullmatch("[a-z0-9_]+", key) and kind in ("surface", "ground", "model") and asset["license"] == "CC0-1.0" and
            asset["source_url"] == f"https://polyhaven.com/a/{key}", "missing CC0 provenance")
    required = {f"textures/{key}_{slot}_4k.jpg" for slot in ("diff", "arm", "nor_gl")}
    if kind == "model":
        required.update({key + ".bin", key + "_4k.gltf"})
    elif kind == "surface":
        required.add(f"textures/{key}_disp_4k.jpg")
    require(sorted(required) == sorted(i["path"] for i in asset["files"]), f"{key}: incomplete file set")
    if catalog is not None:
        require(catalog[key]["type"] == (2 if kind == "model" else 1), f"{key}: wrong API type")
    print(f"Powered by Poly Haven | {key} | CC0-1.0 | {asset['source_url']}", flush=True)
    links = None
    for item in asset["files"]:
        path = source / item["path"]
        url = item["source_url"]
        require(url.startswith("https://dl.polyhaven.org/file/ph-assets/") and
                url.endswith(f"/{key}/{path.name}"), f"{key}: unexpected origin")
        require(not path.is_symlink() and path.resolve().is_relative_to(source.resolve()),
                f"{key}: unsafe source path")
        if not offline and not path.exists():
            if links is None:
                links = links_for(key, kind)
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


def texture(key, slot, source):
    with Image.open(source / f"textures/{key}_{slot}_4k.jpg") as image:
        require(image.size == (SIZE, SIZE) and image.format == "JPEG" and image.mode == "RGB",
                f"{key}: expected a 4096-square RGB map")
        return np.asarray(image)


def bake(key, prefix, stage, source=SOURCE):
    # SRGB image alpha stays linear. Generate color mipmaps in linear light.
    arm = texture(key, "arm", source)
    require(all(np.ptp(arm[:, :, c]) > 0 for c in (0, 1)), f"{key}: missing AO or roughness")
    values = np.arange(256, dtype=np.float32) / 255
    linear = np.where(values <= .04045, values / 12.92, ((values + .055) / 1.055)**2.4)
    hashes = {}
    for kind, slot, alpha in [("color", "diff", 1), ("normal", "nor_gl", 0)]:
        path = stage / f"{prefix}-{kind}.rgba"
        # Keep a lossless, inspectable 4K intermediate with the linear scalar
        # channel in alpha. The byte-exact mip chain is the GPU upload cache.
        png = path.with_suffix(".png")
        level = np.dstack((texture(key, slot, source), arm[:, :, alpha]))
        if source == SOURCE:
            Image.fromarray(level).save(png, compress_level=1)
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


def check_pack(pack, legacy=False):
    document = pack / "package.json"
    require(not pack.is_symlink() and not document.is_symlink() and sha256(document) == (LEGACY_LOCK if legacy else sha256(LOCK)),
            "derived package differs from the reviewed cook")
    info = json.loads(document.read_text())
    if legacy:
        info["manifest_sha256"] = sha256(MANIFEST)
        require(info == json.loads(LOCK.read_text()), "legacy payload differs")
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


def publish_manifest(source, verify):
    local = source / "manifest.json"
    require(not local.is_symlink(), "unsafe manifest")
    if not verify and (not local.exists() or (source == SOURCE and sha256(local) == LEGACY)):
        with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
            pending = Path(tmp) / "manifest"
            pending.write_bytes(MANIFEST.read_bytes())
            pending.replace(local)
    require(sha256(local) == sha256(MANIFEST), "stale license manifest")


def check_nature(folder):
    lock = folder / "nature.lock.json"
    require(not lock.is_symlink() and sha256(lock) == sha256(NATURE_LOCK), "unreviewed nature cook")
    package = json.loads(lock.read_text())
    require(package["manifest_sha256"] == sha256(MANIFEST), "stale nature package")
    for name, pin in package["files"].items():
        path = folder / name
        require(not path.parent.is_symlink() and not path.is_symlink() and sha256(path) == pin,
                f"bad imported file {name}")
    print(f"Verified {len(package['files'])} nature files", sha256(lock))


def cook_nature(assets, stage, tool):
    pins = {}
    for asset in assets:
        key = asset["id"]
        dest = stage / key
        if asset["kind"] == "model":
            proc = subprocess.run([tool, NATURE, dest, "--lods", key], text=True,
                                  stdout=subprocess.PIPE, check=True)
            print(proc.stdout.strip(), flush=True)
            for name in ("lod0.mesh", "lod1.mesh", "lod2.mesh", "proxy.bin"):
                pins[f"{key}/{name}"] = sha256(dest / name)
        else:
            dest.mkdir()
            with Image.open(NATURE / f"textures/{key}_disp_4k.jpg") as image:
                require(image.size == (SIZE, SIZE) and image.format == "JPEG" and
                        image.mode in ("L", "RGB"), f"{key}: invalid displacement")
                height = image.convert("L")
                require(height.getextrema()[0] < height.getextrema()[1], f"{key}: flat displacement")
                (dest / "disp.r8").write_bytes(height.tobytes())
            pins[f"{key}/disp.r8"] = sha256(dest / "disp.r8")
        for name, pin in bake(key, "pbr", dest, NATURE).items():
            pins[f"{key}/{name}"] = pin
    package = dict(schema=1, manifest_sha256=sha256(MANIFEST), resolution=SIZE, mips=MIPS, files=pins)
    (stage / "nature.lock.json").write_text(json.dumps(package, indent=2) + "\n")


def nature(args, assets):
    require(len({a["id"] for a in assets}) == len(assets) and
            all(a["kind"] in ("surface", "model") for a in assets), "invalid nature group")
    offline = args.offline or args.verify_only
    catalog = None
    if not offline and any(not (NATURE / f["path"]).is_file() for a in assets for f in a["files"]):
        with request("https://api.polyhaven.com/assets") as response:
            catalog = json.load(response)
    for asset in assets:
        fetch(asset, offline, NATURE, catalog)
    publish_manifest(NATURE, args.verify_only)
    if not IMPORTED.exists() and not args.verify_only:
        with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
            stage = Path(tmp) / "cook"
            stage.mkdir()
            cook_nature(assets, stage, args.bin / "wind_import")
            check_nature(stage)
            stage.rename(IMPORTED)
    check_nature(IMPORTED)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--offline", action="store_true", help="use only previously downloaded inputs")
    parser.add_argument("--verify-only", action="store_true", help="verify sources and package offline")
    parser.add_argument("--group", choices=("core", "nature", "all"), default="core")
    args = parser.parse_args()
    os.chdir(ROOT)
    groups = [(SOURCE, PACK), (NATURE, IMPORTED)]
    for source, output in groups:
        if (source == SOURCE and args.group == "nature") or (source == NATURE and args.group == "core"):
            continue
        for folder in (CACHE.parent, CACHE, source, source / "textures", output):
            require(not folder.is_symlink(), f"unsafe cache directory {folder}")
            if not args.verify_only and folder != output:
                folder.mkdir(exist_ok=True)
    data = json.loads(MANIFEST.read_text())
    require(data["schema"] == 1 and len(data["assets"]) == 2, "invalid manifest")
    if args.group != "core":
        nature(args, [*data["nature"], data["assets"][0]])
        if args.group == "nature":
            return
    require([a["id"] for a in data["assets"]] == ["boulder_01", "stony_dirt_path"], "wrong core")
    for asset in data["assets"]:
        fetch(asset, args.offline or args.verify_only)
    publish_manifest(SOURCE, args.verify_only)
    # WIND-2 pins the complete manifest. Migrate only the known metadata pair,
    # after checking the old package payload against the unchanged output pins.
    old = PACK / "package.json"
    if not args.verify_only and old.is_file() and not old.is_symlink() and sha256(old) == LEGACY_LOCK:
        check_pack(PACK, legacy=True)
        with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
            pending = Path(tmp) / "package"
            pending.write_bytes(LOCK.read_bytes())
            pending.replace(old)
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
