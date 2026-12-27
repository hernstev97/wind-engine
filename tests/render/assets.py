"""Generate and validate the model entirely on CPU, including corrupt but correctly pinned files."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from editor_asset import marker, publish

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    good = marker()
    for name in ("short", "hash", "license", "symlink"):
        publish(root / name, good)
    publish(root / "tall", marker(True))
    publish(root / "blue", marker(True, True))
    (root / "hash/color.png").write_bytes(b"bad")
    license_file = root / "license/manifest.json"
    license_file.write_text(license_file.read_text().replace("project-original", "unknown"))
    link = root / "symlink/model.bin"
    link.unlink()
    link.symlink_to(root / "short/model.bin")
    for name in ("uri", "range", "material"):
        model = json.loads(good["model.gltf"])
        if name == "uri":
            model["images"][0]["uri"] = "../short/color.png"
        elif name == "range":
            model["accessors"][0]["byteOffset"] = 1024
        else:
            model["materials"][0]["alphaMode"] = "BLEND"
        publish(root / name, {**good, "model.gltf": json.dumps(model).encode()})
    offset = json.loads(good["model.gltf"])["bufferViews"][3]["byteOffset"]
    bad = bytearray(good["model.bin"])
    bad[offset:offset+2] = b"\xff\xff"
    publish(root / "index", {**good, "model.bin": bad})
    publish(root / "truncated", {**good, "model.bin": bad[:15]})
    publish(root / "glTF", {**good, "model.gltf": b"{broken"})
    publish(root / "png", {**good, "color.png": good["color.png"][:43]})
    subprocess.run([sys.argv[1], root], check=True)
