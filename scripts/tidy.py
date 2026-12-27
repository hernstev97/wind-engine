"""Run every project translation unit in the preset, keeping vendor code isolated."""

from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import sys

tool, build = sys.argv[1:]
root = Path(__file__).resolve().parents[1]
directories = {"apps", "engine", "tools", "tests"}
database = json.loads((Path(build) / "compile_commands.json").read_text())
sources = set()
for command in database:
    source = (Path(command["directory"]) / command["file"]).resolve()
    if source.is_relative_to(root) and source.relative_to(root).parts[0] in directories:
        sources.add(source)


def check(source):
    result = subprocess.run(
        [tool, "--quiet", "-p", build, "--config-file=.clang-tidy", str(source)],
        cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    if result.stdout:
        print(result.stdout, flush=True)
    return result.returncode


if not sources:
    sys.exit("No project sources found")
with ThreadPoolExecutor(max_workers=6) as pool:
    status = list(pool.map(check, sorted(sources)))
print(f"clang-tidy: {len(status)} translation units, {sum(bool(i) for i in status)} failed")
sys.exit(int(any(status)))
