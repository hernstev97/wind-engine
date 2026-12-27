"""Generate an original, editable track marker. No downloaded source material."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import zlib


def texture(blue):
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    def pixel(x, y):
        if x < 5 or y < 5 or x >= 251 or y >= 123:
            return bytes((35, 44, 49))
        if (x + abs(y - 64)) % 85 < 25:
            return bytes((251, 247, 215))
        return bytes((23, 112, 253) if blue else (255, 75, 12))

    data = b"".join(b"\0" + b"".join(pixel(x, y) for x in range(256)) for y in range(128))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 256, 128, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b""))


def geometry(tall):
    # glTF uses Y up. Two layouts share a buffer so switching the sign's
    # height edits model.gltf alone. All surfaces use one opaque material.
    raw, views, fields = bytearray(), [], []

    def store(values, kind, fmt, bounds=False):
        data = b"".join(struct.pack("<" + fmt, *value) for value in values)
        fields.append({"bufferView": len(views), "componentType": 5123 if fmt == "H" else 5126,
                       "type": kind, "count": len(values)})
        if bounds:
            fields[-1].update(min=list(map(min, zip(*values))), max=list(map(max, zip(*values))))
        views.append({"buffer": 0, "byteOffset": len(raw), "byteLength": len(data)})
        raw.extend(data)

    def mesh(height):
        points, normals, coords, indices = [], [], [], []

        def box(center, radii, sign=False):
            for axis in range(3):
                a, b = (axis + 1) % 3, (axis + 2) % 3
                for face in (-1, 1):
                    first = len(points)
                    for u, v in [(-1, -1), (1, -1), (1, 1), (-1, 1)]:
                        offset = [0, 0, 0]
                        offset[axis], offset[a], offset[b] = face, face * u, v
                        points.append(tuple(c + d * r for c, d, r in zip(center, offset, radii)))
                        normals.append(tuple(face if k == axis else 0 for k in range(3)))
                        coords.append(((1 + u)/2, (1 - v)/2) if sign and axis == 2 else (.01, .01))
                    indices.extend((first + i,) for i in [0, 1, 2, 2, 3, 0])

        for x in (-1.12, 1.12):
            box((x, height/2 - .25, 0), (.085, height/2 + .25, .085))
            box((x, .12, 0), (.24, .24, .24))
        box((0, height, 0), (1.69, .76, .12), True)
        store(points, "VEC3", "3f", True)
        store(normals, "VEC3", "3f")
        store(coords, "VEC2", "2f")
        store(indices, "SCALAR", "H")

    mesh(1.38)
    mesh(3.83)
    base = 4 if tall else 0
    primitive = {"attributes": {"POSITION": base, "NORMAL": base+1, "TEXCOORD_0": base+2},
                 "indices": base+3, "material": 0}
    model = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
             "nodes": [{"mesh": 0}], "meshes": [{"primitives": [primitive]}],
             "buffers": [{"uri": "model.bin", "byteLength": len(raw)}],
             "bufferViews": views, "accessors": fields, "images": [{"uri": "color.png"}],
             "textures": [{"source": 0}],
             "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0},
                                                     "metallicFactor": .1, "roughnessFactor": .5}}]}
    return {"model.gltf": json.dumps(model, indent=2).encode(), "model.bin": bytes(raw)}


def replace(path, data):
    if path.exists() and path.read_bytes() == data:
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as handle:
        handle.write(data)
    Path(handle.name).replace(path)


def publish(folder, files):
    folder.mkdir(exist_ok=True, parents=True)
    for name, data in files.items():
        replace(folder / name, data)
    manifest = {"schema": 1, "source": "scripts/editor_asset.py", "license": "project-original",
                "sha256": {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}}
    replace(folder / "manifest.json", (json.dumps(manifest, indent=2) + "\n").encode())
    return hashlib.sha256((folder / "manifest.json").read_bytes()).hexdigest()


def marker(tall=False, blue=False):
    return {**geometry(tall), "color.png": texture(blue)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--tall", action="store_true")
    parser.add_argument("--blue", action="store_true")
    args = parser.parse_args()
    if args.out.exists() and any(args.out.iterdir()):
        source = args.out / "manifest.json"
        if not source.is_file() or json.loads(source.read_text()).get("source") != "scripts/editor_asset.py":
            parser.error("Use an empty directory or a previously generated marker")
    print(publish(args.out, marker(args.tall, args.blue)))
