"""Cross-check every imported corner against the licensed glTF, independent of fastgltf."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

from setup_deps import ROOT, require, sha256

source = ROOT / ".cache/pbr/source"
manifest = ROOT / "assets/pbr/manifest.json"
require(sha256(source / "manifest.json") == sha256(manifest), "license manifest changed")
for entry in json.loads(manifest.read_text())["assets"]:
    require(entry["license"] == "CC0-1.0", "unlicensed asset")
    for item in entry["files"]:
        path = source / item["path"]
        require(sha256(path) == item["sha256"], f"hash mismatch {path.name}")
        if path.suffix == ".jpg":
            with Image.open(path) as image:
                require(image.mode == "RGB" and image.size == (4096, 4096), "wrong map")
                image.load()

doc = json.loads((source / "boulder_01_4k.gltf").read_text())
raw = (source / doc["buffers"][0]["uri"]).read_bytes()
primitive = doc["meshes"][0]["primitives"][0]


def accessor(index):
    field = doc["accessors"][index]
    view = doc["bufferViews"][field["bufferView"]]
    components = {"SCALAR": 1, "VEC3": 3, "VEC2": 2}[field["type"]]
    dtype = {5125: "<u4", 5126: "<f4"}[field["componentType"]]
    return np.ndarray((field["count"], components), dtype=dtype, buffer=raw,
                      offset=view.get("byteOffset", 0) + field.get("byteOffset", 0),
                      strides=(view.get("byteStride", components*4), 4))


indices = accessor(primitive["indices"]).reshape(-1)


def field(name):
    values = accessor(primitive["attributes"][name])[indices]
    if values.shape[1] == 3:
        return values[:, [0, 2, 1]] * [1, -1, 1]
    return values


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "readback.mesh"
    process = subprocess.run([sys.argv[1], source, path], capture_output=True, text=True, timeout=90)
    require(process.returncode == 0, process.stderr)
    report = json.loads(process.stdout)
    mesh = np.fromfile(path, "<f4").reshape(-1, 12)
    lock = json.loads((manifest.parent / "package.lock.json").read_text())
    require(report["mesh_sha256"] == sha256(path) == lock["mesh_sha256"] and
            report["manifest_sha256"] == sha256(manifest) == lock["manifest_sha256"] and
            report["recovered_tangents"] == lock["recovered_tangents"] == 1 and
            report["validated_corners"] == len(mesh) == 198366 and report["triangles"] == 66122 and
            report["material_slot"] == primitive["material"] == 0 and report["tangents"] == "MikkTSpace",
            "mismatched import report")
    require(np.isfinite(mesh).all() and np.array_equal(mesh[:, :3], field("POSITION")) and
            np.array_equal(mesh[:, 3:6], field("NORMAL")) and np.array_equal(mesh[:, 6:8], field("TEXCOORD_0")),
            "axis, scale, winding or UV conversion error")
    extent = np.ptp(mesh[:, :3], axis=0)
    require(np.allclose(extent, [1.272136, 1.830334, 1.003830], atol=1e-5), "wrong metric bounds")
    n, t = mesh[:, 3:6], mesh[:, 8:11]
    require(np.allclose(np.linalg.norm(n, axis=1), 1, atol=.001) and
            np.allclose(np.linalg.norm(t, axis=1), 1, atol=.001) and
            abs(np.sum(n*t, axis=1)).max() < .002 and np.all(abs(mesh[:, 11]) == 1), "invalid TBN")
    # Compare Mikk's averaged corner basis with the signed local UV derivative.
    # A few extreme normal seams need not share the face's geometric orientation.
    a, b = mesh[1::3] - mesh[::3], mesh[2::3] - mesh[::3]
    det = a[:, 7]*b[:, 6] - a[:, 6]*b[:, 7]
    require(np.array_equal(mesh[:, 11], np.repeat(np.sign(det), 3)),
            "mixed or incorrect tangent handedness in the V-up baking frame")
    orientation = np.sum(np.repeat(np.cross(a[:, :3], b[:, :3]), 3, axis=0)*n, axis=1)
    sign = np.sign(orientation * np.repeat(det, 3))
    du = np.repeat((b[:, :3]*a[:, 7:8] - a[:, :3]*b[:, 7:8])*np.sign(det[:, None]), 3, axis=0)
    require((sign == mesh[:, 11]).mean() > .999 and (np.sum(du*t, axis=1) > 0).mean() > .995,
            "wrong normal-map handedness or tangent direction")
    print("Validated 198366 corners, 6 x 4096-square maps and metric bounds", extent, sha256(path))
