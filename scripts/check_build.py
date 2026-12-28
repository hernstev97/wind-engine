"""Audit the real project and Jolt compile lines, plus the active Ninja toolchain."""

from pathlib import Path
import subprocess
import sys

from setup_deps import IMPORT
from build_modules import PROJECT_DIRS, ROOT, SOURCES, arguments, commands, cpu_modules, project_file

STRICT = set("-std=c++20 -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion "
             "-Wshadow -Wnon-virtual-dtor".split())
DETERMINISTIC = {"-ffp-contract=off", "-fno-fast-math", "-fno-associative-math"}
UNSAFE = {"-ffast-math", "-Ofast", "-fassociative-math", "-funsafe-math-optimizations",
          "-ffinite-math-only", "-freciprocal-math", "-fno-signed-zeros"}


def check(build, graphics, sanitizer):
    cpu = cpu_modules(build)
    folders = {ROOT / d for d in PROJECT_DIRS} if graphics else cpu.directories
    expected = {p for folder in folders for p in folder.rglob("*") if p.suffix in SOURCES}
    instrumented = {f"-fsanitize={sanitizer}", "-fno-sanitize-recover=all",
                    "-fno-omit-frame-pointer"} if sanitizer else set()
    seen = set()
    jolt_files = 0
    for source, _, entry in commands(build):
        project = project_file(source)
        jolt = source.is_relative_to(ROOT / ".cache/deps/jolt/Jolt")
        if not graphics and source.is_relative_to(ROOT / ".cache/deps") and not jolt:
            if "wind_import" not in cpu.binaries or source.relative_to(ROOT / ".cache/deps").parts[0] not in IMPORT:
                raise ValueError(f"Non-CPU dependency: {source}")
        if not (project or jolt):
            continue
        args = arguments(entry)
        flags = set(args)
        required = instrumented.copy()
        if project:
            seen.add(source)
            required |= STRICT
            if any(f.startswith(("-Wno-", "-flto")) or f == "-w" for f in args):
                raise ValueError(f"Suppressed diagnostic or LTO in {source}")
        if jolt:
            jolt_files += 1
            required.add("-DJPH_CROSS_PLATFORM_DETERMINISTIC")
        if jolt or source in cpu.sources:
            required |= DETERMINISTIC
            if flags & UNSAFE or any(f.startswith(("-ffp-contract=", "-ffp-model="))
                                     and f != "-ffp-contract=off" for f in flags):
                raise ValueError(f"Conflicting floating-point settings in {source}")
        if not required <= flags or not Path(args[0]).name.startswith("clang++"):
            raise ValueError(f"Wrong compiler or missing flags {required - flags} in {source}")
    if not cpu.sources <= seen or (not graphics and seen != cpu.sources):
        raise ValueError(f"CPU manifest mismatch: {cpu.sources - seen or seen - cpu.sources}")
    if seen != expected or not jolt_files:
        raise ValueError(f"Incorrect source coverage ({jolt_files} Jolt files): {expected ^ seen}")
    lines = subprocess.check_output(["ninja", "-C", build, "-t", "commands", "worldctl"], text=True)
    if "sccache " not in lines or "-fuse-ld=mold" not in lines:
        raise ValueError("Missing compiler cache or mold linker in worldctl build")
    print(f"Verified {len(seen)} Wind ({len(cpu.sources)} CPU) + {jolt_files} Jolt sources, "
          f"sanitizer={sanitizer or 'none'}")


if __name__ == "__main__":
    try:
        check(Path(sys.argv[1]), sys.argv[2].upper() in {"ON", "TRUE", "YES", "1"}, sys.argv[3])
    except (OSError, KeyError, ValueError, TypeError, IndexError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
