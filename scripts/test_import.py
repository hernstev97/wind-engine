"""CPU-only generated glTF with known metric basis. Each rejected import must preserve the mesh."""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from PIL import Image

from setup_deps import ROOT, require, sha256


def fixture(root):
    # Three distinct extents plus an asymmetric origin catch swapped axes and incorrect signs.
    fields = [("VEC3", 5126, "<3f", [(1, 2, 3), (3, 2, 3), (1, 6, 6)]),
              ("VEC3", 5126, "<3f", [(0, -.6, .8)] * 3),
              ("VEC2", 5126, "<2f", [(0, 1), (1, 1), (0, 0)]),
              ("SCALAR", 5125, "<I", [(0,), (1,), (2,)])]
    blob = bytearray()
    accessors, views = [], []
    for shape, component, fmt, rows in fields:
        size = len(rows) * struct.calcsize(fmt)
        accessors.append(dict(bufferView=len(views), componentType=component, type=shape, count=3))
        views.append(dict(buffer=0, byteLength=size, byteOffset=len(blob)))
        for row in rows:
            blob.extend(struct.pack(fmt, *row))
    accessors[0].update(min=[1, 2, 3], max=[3, 6, 6])
    (root / "boulder_01.bin").write_bytes(blob)
    manifest = json.loads((ROOT / "assets/pbr/manifest.json").read_text())
    (root / "textures").mkdir()
    for asset in manifest["assets"]:
        for item in asset["files"]:
            if item["path"].endswith(".jpg"):
                Image.new("RGB", (4096, 4096), (128, 128, 255)).save(root / item["path"])
    doc = dict(asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], nodes=[dict(mesh=0)],
               buffers=[dict(uri="boulder_01.bin", byteLength=len(blob))],
               bufferViews=views, accessors=accessors,
               meshes=[dict(primitives=[dict(indices=3, material=0,
                            attributes=dict(POSITION=0, NORMAL=1, TEXCOORD_0=2))])],
               materials=[dict(normalTexture=dict(index=1), pbrMetallicRoughness=dict(
                   metallicFactor=0, baseColorTexture=dict(index=0), metallicRoughnessTexture=dict(index=2)))],
               textures=[dict(source=i) for i in range(3)],
               images=[dict(uri=f"textures/boulder_01_{slot}_4k.jpg") for slot in ("diff", "nor_gl", "arm")])
    return doc, manifest


def run(root):
    doc, manifest = fixture(root)
    gltf = root / "boulder_01_4k.gltf"
    license_file = root / "manifest.json"
    dest = root / "live.mesh"
    results = []

    def pin(content):
        gltf.write_text(content)
        for asset in manifest["assets"]:
            for f in asset["files"]:
                path = root / f["path"]
                f.update(bytes=path.stat().st_size, sha256=sha256(path))
        license_file.write_text(json.dumps(manifest))

    def invoke(code):
        old = sha256(dest) if dest.exists() else None
        proc = subprocess.run([sys.argv[1], root, dest], capture_output=True, text=True, timeout=30)
        data = json.loads(proc.stdout)
        require(proc.returncode == data["exit_code"] == (0 if code == "OK" else 2) and
                data["code"] == code and data["asset_id"] == "boulder_01", str(proc))
        if code != "OK":
            require("boulder_01" in proc.stderr and sha256(dest) == old, "lost previous mesh")
        results.append(code)
        return data

    pin(json.dumps(doc))
    report = invoke("OK")
    corners = list(struct.iter_unpack("<12f", dest.read_bytes()))
    require(len(corners) == 3 and report["mesh_sha256"] == sha256(dest) and
            report["meters_min"] == [1, -6, 2] and report["meters_max"] == [3, -3, 6] and
            report["material_slot"] == report["recovered_tangents"] == 0, "readback")
    for corner, position in zip(corners, [(1, -3, 2), (3, -3, 2), (1, -6, 6)], strict=True):
        require(corner[:3] == position and all(math.isclose(a, b, abs_tol=.00001) for a, b in
                zip(corner[3:6] + corner[8:], (0, -.8, -.6, 1, 0, 0, 1), strict=True)), "basis")
    license_file.unlink()
    invoke("LICENSE_REQUIRED")
    manifest["assets"][0]["license"] = "Unknown"
    pin(json.dumps(doc))
    invoke("LICENSE_REQUIRED")
    manifest["assets"][0]["license"] = "CC0-1.0"
    pin("{")
    invoke("INVALID_GLTF")
    pin(json.dumps(doc))
    gltf.write_text("{}")
    invoke("ASSET_HASH")
    doc["images"][0]["uri"] = "../unlicensed.jpg"
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    doc["images"][0]["uri"] = "textures/boulder_01_diff_4k.jpg"
    doc["materials"][0]["normalTexture"]["index"] = 2
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    doc["materials"][0]["normalTexture"]["index"] = 1
    doc["nodes"][0]["scale"] = [1000, 1000, 1000]
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    del doc["nodes"][0]["scale"]
    doc["bufferViews"][1]["byteLength"] = 4
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    doc["bufferViews"][1]["byteLength"] = 36
    doc["accessors"][3]["byteOffset"] = 4
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    del doc["accessors"][3]["byteOffset"]
    path = root / "boulder_01.bin"
    path.write_bytes(path.read_bytes()[:-4] + struct.pack("<I", 3))
    pin(json.dumps(doc))
    invoke("INVALID_GLTF")
    print("Axis, slot, tangent, bounds and atomic publication checks:", results)


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp))
