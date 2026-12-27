"""Check CPU archives, final executables and their transitive dynamic dependencies."""

from pathlib import Path
import re
import subprocess
import sys

for path in map(Path, sys.argv[1:]):
    command = ["nm", "-uC", str(path)] if path.suffix == ".a" else ["ldd", str(path)]
    listing = subprocess.check_output(command, text=True)
    if re.search(r"\b(?:lib(?:vulkan|SDL|GL|OpenGL|EGL|imgui|cuda|nvidia|drm|OpenCL)|"
                 r"vk[A-Z]\w+|volk[A-Z]|SDL_|ImGui)|not found",
                 listing):
        sys.exit(f"Invalid CPU dependencies for {path.name}:\n{listing}")
    print(f"{path.name} ({command[0]}): OK")
    if command[0] == "ldd":
        print(listing)
