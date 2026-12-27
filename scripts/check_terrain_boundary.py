"""Audit the compiled consumer dependencies and the public world API, including aliases."""

import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
WORLD = ROOT / "engine/world_core"
PRIVATE = WORLD / "src"
PUBLIC = WORLD / "include"
# Bulk data crossing the boundary must have an explicit geometry or scene meaning.
PLANES = {
    "Triangle.indices": "std::array<std::uint32_t, 3>",
    "TerrainChunkMesh.positions": "std::vector<Vec3>",
    "TerrainChunkMesh.normals": "std::vector<Vec3>",
    "TerrainChunkMesh.triangles": "std::vector<Triangle>",
    "TerrainChunkMesh.shore": "std::vector<ShoreSample>",
    "TerrainChunkMesh.water": "std::vector<std::array<WaterVertex, 3>>",
    "Snapshot.chunks": "std::array<std::shared_ptr<const TerrainChunkMesh>, 4>",
    "Snapshot.placements": "std::vector<Placement>",
    "Snapshot.lakes": "std::vector<Lake>",
    "Snapshot.paths": "std::vector<Path>",
    "World.snapshot": "std::shared_ptr<const Snapshot>",
    "World.current": "std::shared_ptr<const State>",
    "World.state_": "std::shared_ptr<const State>",
    "Snapshot.resolve": "const Placement *",
    "Path.points": "std::vector<std::array<float, 2>>",
}
# Fail closed on new storage, type aliases and scalar sample accessors. Neither
# nested namespaces nor differently named containers should escape review.
VALUE_FIELDS = {"float", "bool", "int", "std::uint32_t", "std::uint64_t", "std::string",
                "std::mutex", "Vec3", "Handle"}
VALUE_RESULTS = {"Status", "bool", "World &", "std::optional<Hit>"}
HEADERS = {".hpp", ".h", ".hh", ".hxx", ".inl", ".ipp"}
SOURCES = HEADERS | {".cpp", ".cxx", ".c", ".cc", ".ixx", ".slang", ".hlsl", ".glsl"}
RAW = re.compile(r"world_core[/\\]+src|world\s*::\s*detail|"
                 r"height_?(?:field|map|grid|samples|at\b)|\bheights\b|\bheight\s*\(",
                 re.IGNORECASE)


def check_declarations(scope, found, prefix=""):
    for decl in scope.get("inner", []):
        if decl.get("isImplicit"):
            continue
        key = prefix + decl.get("name", "")
        kind = decl["kind"]
        if kind in {"NamespaceDecl", "CXXRecordDecl"}:
            check_declarations(decl, found, key + ".")
        elif kind in {"ClassTemplateDecl", "FunctionTemplateDecl"}:
            check_declarations(decl, found, prefix)
        elif kind in {"FieldDecl", "VarDecl", "CXXMethodDecl", "FunctionDecl", "CXXConversionDecl",
                      "TypeAliasDecl", "TypedefDecl"}:
            typename = decl["type"]["qualType"]
            if kind in {"CXXMethodDecl", "FunctionDecl", "CXXConversionDecl"}:
                typename = typename.partition("(")[0].strip()
                if typename in VALUE_RESULTS:
                    continue
            elif typename in VALUE_FIELDS:
                continue
            if key == "ShoreSample.wetness" and typename == "float":
                continue
            if PLANES.get(key) != typename or key in found:
                raise ValueError(f"Unapproved public world storage or accessor: {key}: {typename}")
            found.add(key)


def inspect_api(compiler, extra=""):
    headers = sorted(h for h in PUBLIC.rglob("*") if h.suffix in HEADERS)
    source = "".join(f'#include "{h}"\n' for h in headers) + extra
    cmd = [compiler, "-std=c++20", "-x", "c++", "-fsyntax-only", f"-I{PUBLIC}", "-Xclang",
           "-ast-dump=json", "-Xclang", "-ast-dump-filter=wind::world", "-"]
    stream = subprocess.check_output(cmd, input=source, text=True)
    found = set()
    while stream.strip():
        node, end = json.JSONDecoder().raw_decode(stream.lstrip())
        stream = stream.lstrip()[end:]
        check_declarations(node, found)
    if found != PLANES.keys():
        raise ValueError(f"Missing reviewed world API: {PLANES.keys() - found}")


def dependency(obj, path):
    if not obj.startswith("engine/world_core/CMakeFiles/world_core.dir/") and path.is_relative_to(PRIVATE):
        raise ValueError(f"{obj}: private world dependency {path}")


def check_graph(build):
    # Ninja records paths after preprocessing. This also sees relative, indirect and macro includes.
    output = subprocess.check_output(["ninja", "-C", build, "-t", "deps"], text=True)
    consumers = set()
    obj = ""
    for line in output.splitlines():
        if line and not line.startswith(" "):
            obj = line.partition(": #deps")[0]
        elif obj.startswith(("apps/", "engine/", "tools/", "tests/")) and "/jolt/" not in obj:
            path = (build / line.strip()).resolve()
            dependency(obj, path)
            if path.is_relative_to(PUBLIC) and not obj.startswith("engine/world_core/"):
                consumers.add(obj)
    required = ["sim_core.dir", "worldctl.dir"]
    if re.search(r"^WIND_GRAPHICS:BOOL=ON$", (build / "CMakeCache.txt").read_text(), re.MULTILINE):
        required.extend(["render_vk.dir", "wind_editor.dir", "rendercheck.dir"])
    if not all(any(name in obj for obj in consumers) for name in required):
        raise ValueError("Missing compiled consumer dependencies")
    print(f"Checked Ninja dependencies of {len(consumers)} world consumers")


def check_source(name, text):
    match = RAW.search(re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.DOTALL))
    if match:
        raise ValueError(f"{name}: illegal terrain access {match.group()}")


def expect_rejection(function, *args):
    try:
        function(*args)
    except ValueError as error:
        print("Rejected negative control:", error)
        return
    raise AssertionError(f"Boundary check missed {args}")


if __name__ == "__main__":
    compiler, directory = sys.argv[1:]
    inspect_api(compiler)
    check_graph(Path(directory).resolve())
    for module in ("engine", "tools", "apps", "tests"):
        for path in (ROOT / module).rglob("*"):
            if path.suffix in SOURCES and not path.is_relative_to(PRIVATE):
                check_source(path.relative_to(ROOT), path.read_text())
    expect_rejection(inspect_api, compiler, """
      namespace wind::world {
        using Cells = std::vector<int>;
        struct Export { Cells data; };
      }""")
    expect_rejection(inspect_api, compiler, """
      namespace wind::world::nested { struct Export { int at(int x, int y) const; }; }""")
    expect_rejection(dependency, "engine/sim_core/consumer.cpp.o", PRIVATE / "model.hpp")
    expect_rejection(check_source, "consumer", "auto z = t.height(x, y);")
    print("Terrain boundary: reviewed public storage, compiler dependencies and consumer sources")
