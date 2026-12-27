"""Compile public headers alone and inspect the actual transitive include tree."""

from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
includes = sorted((root / "engine").glob("*/include"))
forbidden = re.compile(
    r"(^|[/\\])(vulkan[^/]*|vk_[^/]*|volk|sdl\d*[^/]*|imgui[^/]*|jolt|nlohmann|"
    r"json[^/]*|simdjson[^/]*)([./\\]|$)", re.IGNORECASE)
headers = sorted(h for inc in includes for h in inc.rglob("*")
                 if h.suffix in {".h", ".hpp", ".hh", ".hxx", ".inl"})
if not headers:
    sys.exit("No public headers discovered")
for header in headers:
    cmd = [sys.argv[1], "-std=c++20", "-pedantic-errors", "-Werror", "-fsyntax-only",
           "-H", "-x", "c++", "-", *(f"-I{inc}" for inc in includes)]
    run = subprocess.run(cmd, input=f'#include "{header}"\n', text=True,
                         stderr=subprocess.PIPE)
    if run.returncode:
        sys.exit(run.stderr)
    for line in run.stderr.splitlines():
        depth, _, path = line.partition(" ")
        if not depth.startswith("."):
            continue
        if forbidden.search(path):
            sys.exit(f"{header}: forbidden dependency {line}")
        if Path(path).is_relative_to(root / "engine") and len(depth) > 3:
            sys.exit(f"{header}: more than two internal hops {line}")
    print(f"Standalone: {header.relative_to(root)}")
