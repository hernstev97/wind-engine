"""Offline cross-checks of the real CC0 files. No graphics process or API."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw

from setup_deps import ROOT, require, sha256
from setup_pbr import (IMPORTED, MANIFEST, MAP_BYTES, NATURE, SIZE, check_nature, fetch)


def original(key):
    doc = json.loads((NATURE / f"{key}_4k.gltf").read_text())
    raw = (NATURE / f"{key}.bin").read_bytes()
    primitive = doc["meshes"][0]["primitives"][0]

    def read(index):
        field = doc["accessors"][index]
        view = doc["bufferViews"][field["bufferView"]]
        dtype = np.dtype({5123: "<u2", 5125: "<u4", 5126: "<f4"}[field["componentType"]])
        width = {"SCALAR": 1, "VEC3": 3, "VEC2": 2}[field["type"]]
        return np.ndarray((field["count"], width), dtype, raw,
                          offset=view.get("byteOffset", 0) + field.get("byteOffset", 0),
                          strides=(view.get("byteStride", width * dtype.itemsize), dtype.itemsize))

    indices = read(primitive["indices"]).ravel()
    pos, normal, uv = (read(primitive["attributes"][k])[indices] for k in ("POSITION", "NORMAL", "TEXCOORD_0"))
    return np.column_stack((pos[:, 0], -pos[:, 2], pos[:, 1], normal[:, 0], -normal[:, 2], normal[:, 1], uv))


def rows(m):
    return np.ascontiguousarray(m).view(np.dtype((np.void, m.shape[1] * m.itemsize))).ravel()


def geometry(mesh, source, level):
    require(np.isfinite(mesh).all(), "non-finite mesh")
    if level == 0:
        require(np.array_equal(mesh[:, :8], source), "glTF axis, winding or attribute mismatch")
    else:
        require(np.isin(rows(mesh[:, :8]), rows(source)).all(), "invented UV or normal")
    p, n, t = mesh[:, :3], mesh[:, 3:6], mesh[:, 8:11]
    for fn in (np.min, np.max):
        require(np.array_equal(fn(p, axis=0), fn(source[:, :3], axis=0)), "shifted metric bounds")
    require(np.allclose(np.linalg.norm(n, axis=1), 1, atol=.001) and
            np.allclose(np.linalg.norm(t, axis=1), 1, atol=.001) and
            abs(np.sum(n*t, axis=1)).max() < .002, "invalid basis")
    a, b = mesh[1::3] - mesh[::3], mesh[2::3] - mesh[::3]
    face = np.cross(a[:, :3], b[:, :3])
    det = a[:, 7]*b[:, 6] - a[:, 6]*b[:, 7]
    require((np.linalg.norm(face, axis=1) > 0).all() and (det != 0).all() and
            np.array_equal(np.sign(det).repeat(3), mesh[:, 11]), "degenerate face or tangent sign")
    # Smooth normals on the original scans include a few sharp cusps. No
    # newly formed triangle may face away from its averaged vertex normals.
    suspect = (face*n.reshape(-1, 3, 3).sum(1)).sum(1) <= 0
    require(suspect.mean() < .002 and np.isin(rows(mesh[:, :8].reshape(-1, 24)[suspect]),
                                               rows(source.reshape(-1, 24))).all(), "flipped face")
    _, idx = np.unique(p, axis=0, return_inverse=True)
    idx = idx.ravel()
    other = np.roll(idx.reshape(-1, 3), -1, axis=1).ravel()
    edge = (idx.astype(np.int64) << 32) + other
    reverse = (other.astype(np.int64) << 32) + idx
    require(len(np.unique(edge)) == len(edge) and np.array_equal(np.sort(edge), np.sort(reverse)),
            "open, misoriented or non-manifold edge")


def material(asset):
    key = asset["id"]
    folder = IMPORTED / key
    with Image.open(NATURE / f"textures/{key}_arm_4k.jpg") as arm:
        for name, slot, channel in [("color", "diff", "G"), ("normal", "nor_gl", "R")]:
            path = folder / f"pbr-{name}.rgba"
            require(path.stat().st_size == MAP_BYTES, "mip chain")
            rgba = np.memmap(path, np.uint8, "r", shape=(SIZE, SIZE, 4))
            with Image.open(NATURE / f"textures/{key}_{slot}_4k.jpg") as image:
                require(np.array_equal(rgba[:, :, :3], np.asarray(image)) and
                        np.array_equal(rgba[:, :, 3], np.asarray(arm.getchannel(channel))) and
                        np.ptp(rgba[:, :, 3]) > 0, "missing or swapped map")
            if name == "normal":
                # JPEG chroma and linear filtering change vector length. Decode
                # like mappedNormal, then check the actual directional field.
                for strip in np.split(rgba, 16):
                    raw = strip[:, :, :3].astype(np.float32)/127.5 - 1
                    length = np.linalg.norm(raw, axis=2, keepdims=True)
                    require(length.min() > .01, "collapsed normal map")
                    unit = raw / length
                    require(np.allclose(np.linalg.norm(unit, axis=2), 1, atol=1e-6) and
                            unit[:, :, 2].mean() > .5, "invalid normal field")
    if asset["kind"] == "surface":
        with Image.open(NATURE / f"textures/{key}_disp_4k.jpg") as image:
            require((folder / "disp.r8").read_bytes() == image.convert("L").tobytes(), "displacement")


def silhouettes(mesh):
    p = mesh[:, :3]
    scaled = (p-p.min(0))*508/np.ptp(p, axis=0).max() + 1
    for axis in range(3):
        image = Image.new("1", (512, 512))
        draw = ImageDraw.Draw(image)
        plane = scaled[:, [axis, (axis+1) % 3]]
        for triangle in plane.reshape(-1, 6).tolist():
            draw.polygon(triangle, fill=1)
        yield np.asarray(image)


def model(asset, dest):
    key = asset["id"]
    source = original(key)
    expected = np.asarray(asset.get("dimensions_mm", [1272.683, 1830.734, 1003.892])) / 1000
    require(np.allclose(np.ptp(source[:, :3], axis=0), expected, rtol=.005), "wrong API scale")
    proc = subprocess.run([sys.argv[1], NATURE, dest, "--lods", key], capture_output=True, text=True, timeout=300)
    require(proc.returncode == 0, proc.stderr)
    report = json.loads(proc.stdout)
    require(report["asset_id"] == key and len(report["lods"]) == 3, "wrong asset or LOD count")
    for name in ("lod0.mesh", "lod1.mesh", "lod2.mesh", "proxy.bin"):
        require(sha256(dest / name) == sha256(IMPORTED / key / name), "repeated import differs")
    counts = []
    overlap = []
    reference = list(silhouettes(source))
    for i, info in enumerate(report["lods"]):
        mesh = np.fromfile(dest / f"lod{i}.mesh", "<f4").reshape(-1, 12)
        geometry(mesh, source, i)
        if i:
            for a, b in zip(reference, silhouettes(mesh), strict=True):
                overlap.append((a & b).sum() / (a | b).sum())
        counts.append(len(mesh)//3)
        require(info["triangles"] == counts[-1] and info["tangents"] == "MikkTSpace", "wrong report")
    require(counts[0] > counts[1] > counts[2] and counts[2] < .3*counts[0], "insufficient reduction")
    require(min(overlap) >= .98, "silhouette changed")
    print(key, counts, f"minimum silhouette IoU {min(overlap):.5f}", flush=True)


def main():
    os.chdir(ROOT)
    data = json.loads(MANIFEST.read_text())
    check_nature(IMPORTED)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for asset in [*data["nature"], data["assets"][0]]:
            fetch(asset, True, NATURE)
            material(asset)
            if asset["kind"] == "model":
                model(asset, root / asset["id"])
        # A modified local license must never authorize the LOD path.
        data["nature"][0]["license"] = "unknown"
        (root / "manifest.json").write_text(json.dumps(data))
        key = data["nature"][0]["id"]
        before = sha256(root / key / "lod0.mesh")
        bad = subprocess.run([sys.argv[1], root, root / key, "--lods", key], text=True, capture_output=True)
        require(bad.returncode == 2 and json.loads(bad.stdout)["code"] == "LICENSE_REQUIRED"
                and sha256(root / key / "lod0.mesh") == before, "license gate or atomicity")


if __name__ == "__main__":
    main()
