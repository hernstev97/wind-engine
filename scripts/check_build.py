"""Audit the real project and Jolt compile lines, plus the active Ninja toolchain."""

import json
from pathlib import Path
import shlex
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
build = Path(sys.argv[1])
graphics = sys.argv[2].upper() in {"ON", "TRUE", "YES", "1"}
sanitizer = sys.argv[3]
strict = set("-std=c++20 -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion "
             "-Wshadow -Wnon-virtual-dtor".split())
deterministic = {"-ffp-contract=off", "-fno-fast-math", "-fno-associative-math"}
instrumented = {f"-fsanitize={sanitizer}", "-fno-sanitize-recover=all",
                "-fno-omit-frame-pointer"} if sanitizer else set()

simulation = {"engine/world_core", "engine/sim_core", "engine/nature_sim", "tests/nature"}
simulation.update({"engine/placement_core", "tests/placement"})
simulation.update({"engine/replay_core", "tests/replay"})
folders = {"engine", "tools", "apps", "tests"} if graphics else simulation | {
    "tools/worldctl", "tests/world", "tests/sim"}
expected = {file for folder in folders for file in (root / folder).rglob("*.cpp")}
seen = set()
jolt_files = 0
for entry in json.loads((build / "compile_commands.json").read_text()):
    source = (Path(entry["directory"]) / entry["file"]).resolve()
    project = source.is_relative_to(root) and source.relative_to(root).parts[0] in {
        "engine", "tools", "apps", "tests"}
    jolt = source.is_relative_to(root / ".cache/deps/jolt/Jolt")
    if not graphics and source.is_relative_to(root / ".cache/deps") and not jolt:
        sys.exit(f"Non-CPU dependency: {source}")
    if not (project or jolt):
        continue
    args = shlex.split(entry["command"])
    flags = set(args)
    required = instrumented.copy()
    if project:
        seen.add(source)
        required |= strict
        if any(f.startswith(("-Wno-", "-flto")) or f == "-w" for f in args):
            sys.exit(f"Suppressed diagnostic or LTO in {source}")
    if jolt:
        jolt_files += 1
        required.add("-DJPH_CROSS_PLATFORM_DETERMINISTIC")
    if jolt or any(source.is_relative_to(root / folder) for folder in simulation):
        required |= deterministic
        if flags & {"-ffast-math", "-Ofast", "-fassociative-math", "-ffp-contract=fast"}:
            sys.exit(f"Conflicting floating-point settings in {source}")
    if not required <= flags or not Path(args[0]).name.startswith("clang++"):
        sys.exit(f"Wrong compiler or missing flags {required - flags} in {source}")
if seen != expected or not jolt_files:
    sys.exit(f"Incorrect source coverage ({jolt_files} Jolt files): {expected ^ seen}")
commands = subprocess.check_output(["ninja", "-C", build, "-t", "commands", "worldctl"], text=True)
if "sccache " not in commands or "-fuse-ld=mold" not in commands:
    sys.exit("Missing compiler cache or mold linker in worldctl build")
print(f"Verified {len(seen)} Wind + {jolt_files} Jolt sources, sanitizer={sanitizer or 'none'}")
