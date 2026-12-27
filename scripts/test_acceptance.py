#!/usr/bin/env python3
"""Exercise both real CLIs, damaging only a disposable copy of a completed bundle."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from PIL import Image

from setup_deps import ROOT, require, sha256
from wind_doctor import gpu_lock


def expect(script, *args, exit_code=0, message="", **env):
    result = subprocess.run([sys.executable, "-B", ROOT / "scripts" / script, *args],
                            env=dict(os.environ, **env), capture_output=True, text=True, timeout=90)
    print(result.stderr.strip(), f"(exit {result.returncode})", flush=True)
    require(result.returncode == exit_code and message in result.stderr, result.stdout)
    data = json.loads(result.stdout)
    require(data["status"] == ("FAIL" if exit_code else "PASS"), result.stdout)
    return data


def test_readback(copy, data):
    """Re-seal individual regressions in the disposable copy to isolate the pixel checks."""
    manifest, seal = copy / "bundle.json", copy / "bundle.sha256"

    def reject(name, edit, reason):
        target = copy / name
        original = target.read_bytes()
        target.chmod(0o644)
        with Image.open(target) as source:
            image = source.copy()
        edit(image)
        image.save(target)
        data["files"][name] = sha256(target)
        manifest.write_text(json.dumps(data))
        seal.write_text(sha256(manifest))
        expect("acceptance_bundle.py", "--verify", manifest, exit_code=2, message=reason)
        target.write_bytes(original)
        data["files"][name] = sha256(target)

    if "terrain" in data:
        # A crop of the center alone misses a partially updated client.
        reject("proof/window-before.png", lambda frame: frame.putpixel((700, 0), (0, 0, 0)),
               "terrain window and PNG differ")
        # The disabled pass must be white even when the file has been re-sealed.
        reject("proof/no-gtao/view-0/gtao.png", lambda frame: frame.putpixel((470, 240), (0, 0, 0)),
               "Invalid GTAO contact response")
        return

    # Recreate the front-facing normal on the reverse side of the card.
    reject("proof/sun-10/view-2/normal.png", lambda frame: frame.putpixel((100, 330), (127, 0, 127)),
           "wrong gray card normal")
    # The first 17 rows can still show the previous exposure during a client update.
    with Image.open(copy / "proof/shader-edited.png") as edited:
        strip = edited.crop((0, 0, edited.width, 17))
    reject("proof/shader-restored.png", lambda frame: frame.paste(strip), "partial client update: shader-restored")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    path = parser.parse_args().manifest
    doctor = "wind_doctor.py"
    bundle = "acceptance_bundle.py"
    with tempfile.TemporaryDirectory() as tmp:
        with gpu_lock():
            expect(doctor, exit_code=5, message="GPU_BUSY")
        expect(doctor, exit_code=5, message="VALIDATION_MISSING", VK_LAYER_PATH=tmp)
        expect(doctor)
        pin = sha256(path)
        expect(bundle, "--verify", path, "--sha256", pin)
        copy = Path(tmp) / "copy"
        shutil.copytree(path.parent, copy)
        for directory in [copy, *copy.rglob("*")]:
            if directory.is_dir():
                directory.chmod(0o755)
        manifest = copy / "bundle.json"
        for name in ("bin/rendercheck", "proof/after/view-0/rgb.png"):
            target = copy / name
            original = target.read_bytes()
            target.chmod(0o644)
            target.write_bytes(original + b"!")
            expect(bundle, "--verify", manifest, exit_code=2, message=f"SHA-256 mismatch: {name}")
            target.write_bytes(original)
        # A controlled one-pixel delta exercises decoding in --compare.
        name = ("proof/cone/view-1/normal.png" if "terrain" in json.loads(manifest.read_text())
                else "proof/playback-stop.png")
        frame = copy / name
        frame.chmod(0o644)
        with Image.open(frame) as image:
            image.putpixel((0, 0), tuple(255 - v for v in image.getpixel((0, 0))))
            image.save(frame)
        data = json.loads(manifest.read_text())
        data["files"][name] = sha256(frame)
        manifest.chmod(0o644)
        manifest.write_text(json.dumps(data))
        seal = copy / "bundle.sha256"
        seal.chmod(0o644)
        seal.write_text(sha256(manifest))
        diff = expect(bundle, "--compare", path, manifest)
        require(diff["changed_pixels"] == {name: 1}, "did not detect exactly one changed pixel")
        expect(bundle, "--verify", manifest, "--sha256", pin, exit_code=2, message="bundle.json SHA-256")
        if "proof/card.json" in data["files"] or "proof/no-gtao/report.json" in data["files"]:
            test_readback(copy, data)
        # Re-seal the malformed manifest to exercise semantic checks beyond the checksum.
        del data["metrics"]["e2e_change_to_png_ms"]
        manifest.write_text(json.dumps(data))
        seal.write_text(sha256(manifest))
        expect(bundle, "--verify", manifest, exit_code=2, message="inconsistent metrics")
        expect(bundle, "--verify", path, "--sha256", pin)


if __name__ == "__main__":
    main()
