"""Run clang-tidy on a Wind compilation database, excluding vendor code."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import time

from build_modules import HEADERS, ROOT, arguments, commands, cpu_modules, project_file


def git(*args):
    result = subprocess.run(["git", *args], cwd=ROOT, capture_output=True)
    if result.returncode:
        raise ValueError(result.stderr.decode(errors="replace").strip())
    return os.fsdecode(result.stdout)


def changed_files(ref):
    try:
        base = git("rev-parse", "--verify", "--end-of-options", ref + "^{commit}").strip()
    except ValueError as error:
        raise ValueError(f"Invalid --changed base {ref!r}: {error}") from error
    # Keep upstream-only changes out of a feature branch's feedback loop.
    paths = git("diff", "--merge-base", "--name-only", "--no-renames", "-z", base, "--")
    paths += git("ls-files", "--others", "--exclude-standard", "-z")
    return {ROOT / path for path in paths.split("\0") if path}


def dependencies(command):
    # Re-scan includes with the actual defines and search paths. Ninja's cached
    # dependency graph can be absent or stale immediately after a header edit.
    source, directory, entry = command
    flags = [arg for arg in arguments(entry) if arg != "-c"]
    if "-o" in flags:
        pos = flags.index("-o")
        del flags[pos:pos + 2]
    result = subprocess.run([*flags, "-MM", "-MT", "deps", "-MF", "-"], cwd=directory,
                            capture_output=True, text=True)
    if result.returncode or not result.stdout.startswith("deps:"):
        raise ValueError(f"Cannot read includes for {source}: {result.stderr.strip()}")
    paths = shlex.split(result.stdout[5:].replace("\\\n", " ").replace("$$", "$"))
    return source, {(directory / path).resolve() for path in paths}


def select(args, pool):
    units = [c for c in commands(args.build) if project_file(c[0])]
    sources = {c[0] for c in units}
    if not sources:
        raise ValueError("No project sources found")
    if args.cpu_only:
        cpu = cpu_modules(args.build).sources
        if not cpu <= sources:
            raise ValueError(f"CPU sources missing from compile_commands.json: {sorted(cpu - sources)}")
        sources = cpu
    for path in sources:
        if not path.is_file():
            raise ValueError(f"Missing translation unit: {path}")
    if args.changed is not None:
        files = changed_files(args.changed)
    elif args.files:
        files = {path.resolve() for path in args.files}
        for path in files:
            if not path.is_file():
                raise ValueError(f"Missing file: {path}")
            if not project_file(path) or (path not in sources and path.suffix not in HEADERS):
                raise ValueError(f"Outside the selected build: {path}")
    else:
        return sources

    selected = sources & files
    headers = {p for p in files if project_file(p) and p.suffix in HEADERS}
    if headers:
        scan = [c for c in units if c[0] in sources and c[0] not in selected]
        for source, includes in pool.map(dependencies, scan):
            if includes & headers:
                selected.add(source)
    return selected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool", help="clang-tidy executable")
    parser.add_argument("build", type=Path, help="directory containing compile_commands.json")
    parser.add_argument("--cpu-only", action="store_true", help="only targets in wind_modules.json")
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--changed", metavar="BASE", help="changes since the merge base, including untracked files")
    scope.add_argument("--files", type=Path, nargs="+", help="project sources or headers and their consumers")
    parser.add_argument("-j", "--jobs", type=int, default=min(6, len(os.sched_getaffinity(0))),
                        help="parallel workers (default: available CPUs, up to 6)")
    parser.add_argument("--report", type=Path, help="write the summary and slowest units as JSON")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("jobs must be positive")
    args.build = args.build.resolve()

    def check(source):
        start = time.perf_counter()
        with subprocess.Popen(
            [args.tool, "--quiet", "-p", args.build, "--config-file=.clang-tidy", source],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        ) as process:
            # Drain diagnostics before waiting. wait4 reaps only this worker's
            # child, even when several other translation units finish first.
            output = process.stdout.read()
            _, status, usage = os.wait4(process.pid, 0)
            process.returncode = os.waitstatus_to_exitcode(status)
        wall = round(1000 * (time.perf_counter() - start), 2)
        cpu = round(1000 * (usage.ru_utime + usage.ru_stime), 2)
        if output:
            print(output, flush=True)
        return {"source": str(source.relative_to(ROOT)), "ms": wall, "wall_ms": wall,
                "cpu_ms": cpu, "exit": process.returncode}

    start = time.perf_counter()
    try:
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            selected = sorted(select(args, pool))
            if args.changed is not None or args.files:
                print(f"Selected {len(selected)} translation units:", flush=True)
                for source in selected:
                    print(f"  {source.relative_to(ROOT)}", flush=True)
            results = list(pool.map(check, selected))
        elapsed = round(1000 * (time.perf_counter() - start), 2)
        failed = sum(r["exit"] != 0 for r in results)
        slowest = sorted(results, key=lambda r: -r["wall_ms"])[:5]
        print(f"Slowest translation units (top 5, {elapsed:.2f} ms total):")
        for entry in slowest:
            print(f"  wall {entry['wall_ms']:10.2f} ms  CPU (user+sys) {entry['cpu_ms']:10.2f} ms"
                  f"  {entry['source']}")
        summary = f"clang-tidy: {len(results)} translation units, {failed} failed"
        print(summary)
        if args.report:
            data = {"summary": summary, "count": len(results), "failed": failed,
                    "elapsed_ms": elapsed, "slowest": slowest}
            args.report.write_text(json.dumps(data) + "\n")
        return int(bool(failed))
    except (OSError, KeyError, ValueError, TypeError, IndexError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    sys.exit(main())
