#!/usr/bin/env python3
"""Isolate Cycles from all hardware graphics devices, including EGL discovery."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import time
import sys

from setup_deps import ROOT, require, sha256

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--out", type=Path, required=True)
parser.add_argument("--samples", type=int, default=512)
variant = parser.add_mutually_exclusive_group()
variant.add_argument("--gi", action="store_true")
variant.add_argument("--rapids", type=Path, help="rapids views/main with the exported terrain mesh")
args = parser.parse_args()
os.chdir(ROOT)
out = args.out.resolve()
require(out.is_relative_to(ROOT / "runs") and 1 <= args.samples <= 4096, "use runs/ and 1..4096 samples")
out.mkdir(parents=True, exist_ok=False)
inputs = [Path(path) for path in ("examples/pbr/scene.json", "examples/pbr/views.json",
          "assets/pbr/manifest.json", "scripts/reference_cycles.py", "scripts/render_reference.py")]
if args.gi:
    inputs[:2] = [Path("examples/gi/scene.json"), Path("examples/gi/views.json")]
if args.rapids:
    require(args.rapids.resolve().is_relative_to(ROOT / "runs"), "use runs/ for rapids input")
    subprocess.run([sys.executable, "scripts/setup_pbr.py", "--group", "nature", "--verify-only"], check=True)
    inputs.extend([Path("scripts/reference_rapids.py"), args.rapids/"report.json",
                   args.rapids/"terrain.f32", args.rapids/"shore.f32", args.rapids/"details.f32", Path("assets/pbr/nature.lock.json")])
for asset in json.loads(inputs[2].read_text())["assets"]:
    require(asset["license"] == "CC0-1.0", "unlicensed asset")
    for item in asset["files"]:
        src = Path(".cache/pbr/source") / item["path"]
        require(sha256(src) == item["sha256"], "scan hash mismatch")
        inputs.append(src)
hashes = {str(path): sha256(path) for path in inputs}
cmd = ["bwrap", "--ro-bind", "/", "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp",
       "--unshare-pid", "--unshare-net", "--bind", out, out, "--unsetenv", "DISPLAY", "--unsetenv",
       "WAYLAND_DISPLAY", "--setenv", "HOME", "/tmp", "--setenv", "CUDA_VISIBLE_DEVICES", "-1",
       "--setenv", "LIBGL_ALWAYS_SOFTWARE", "1", "--setenv", "__EGL_VENDOR_LIBRARY_FILENAMES",
       "/usr/share/glvnd/egl_vendor.d/50_mesa.json", "--setenv", "VK_DRIVER_FILES",
       "/usr/share/vulkan/icd.d/lvp_icd.json", "--", "blender", "--background", "--factory-startup",
       "--disable-autoexec", "--engine", "CYCLES", "--python-exit-code", "1", "--python",
       "scripts/reference_cycles.py", "--", "--cycles-device", "CPU", "--output-dir", out,
       "--samples", str(args.samples)]
if args.gi:
    cmd.append("--gi")
if args.rapids:
    cmd.extend(["--rapids", args.rapids.resolve()])
start = time.perf_counter_ns()
with (out / "cycles.log").open("xb") as log:
    proc = subprocess.run(cmd, check=True, stdout=log, stderr=subprocess.STDOUT)
elapsed = (time.perf_counter_ns()-start)/1e6
require(hashes == {str(path): sha256(path) for path in inputs}, "inputs changed during render")
(out / "inputs.json").write_text(json.dumps(hashes, indent=2) + "\n")
(out / "run.json").write_text(json.dumps({
    "command": list(map(str, cmd)), "exit": proc.returncode, "wall_ms": elapsed,
    "outputs_sha256": {name: sha256(out / name) for name in
                       (("cycles.json", "cycles.png", "linear.exr", "inputs.json", "cycles.log") +
                        (() if args.rapids else ("cycles-rear.png", "linear-rear.exr")))}
}, indent=2) + "\n")
print(out / "cycles.png")
