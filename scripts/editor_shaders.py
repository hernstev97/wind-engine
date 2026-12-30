"""Publish a complete Slang generation only after validation and reflection."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from shader import reflect

ENTRIES = (
    ("composeMain", "compute", "composite.slang"),
    ("gtaoMain", "compute", "composite.slang"),
    ("cullMain", "compute", "scene.slang"),
    ("skyMain", "compute", "scene.slang"),
    ("projectMain", "compute", "scene.slang"),
    ("vertexMain", "vertex", "scene.slang"),
    ("shadowMain", "vertex", "scene.slang"),
    ("pixelMain", "fragment", "scene.slang"),
    ("reflectionMain", "fragment", "scene.slang"),
    ("grassVertex", "vertex", "grass.slang"),
    ("grassShadow", "vertex", "grass.slang"),
    ("grassPixel", "fragment", "grass.slang"),
    ("grassCull", "compute", "grass_cull.slang"),
    ("grassCompact", "compute", "grass_cull.slang"),
    ("waterMain", "fragment", "scene.slang"),
    ("taaMain", "compute", "taa.slang"),
    ("giMain", "compute", "composite.slang"),
    ("giResolve", "compute", "composite.slang"),
    ("contactMain", "compute", "composite.slang"),
    ("fogMain", "compute", "atmosphere.slang"),
    ("bloomDown", "compute", "optics.slang"),
    ("bloomUp", "compute", "optics.slang"),
    ("exposureMain", "compute", "optics.slang"),
    ("displayMain", "compute", "optics.slang"),
    ("mistMain", "fragment", "scene.slang"),
    ("cliffVertex", "vertex", "cliff.slang"),
    ("cliffShadow", "vertex", "cliff.slang"),
    ("cliffPixel", "fragment", "cliff.slang"),
    ("cliffMirror", "fragment", "cliff.slang"),
    ("classifyClusters", "compute", "cluster_cull.slang"),
    ("recoverClusters", "compute", "cluster_cull.slang"),
    ("reduceDepth", "compute", "hiz.slang"),
    ("windFieldMain", "compute", "wind_field.slang"),
)
SOURCES = ("cliff.slang", "clusters.slang", "cluster_cull.slang", "hiz.slang", "wind_field.slang", "wind_sample.slang", "ground_root.slang", "ground_blend.slang",
           "immersion.slang", "srgb.slang", "view.slang", "sky_hillaire.slang", "shadow_pcf.slang", "pbr_metallic_roughness.slang",
           "landscape.slang", "water.slang", "gtao.slang", "tonemap_agx.slang", "scene.slang", "composite.slang",
           "grass.slang", "surface_output.slang", "grass_cull.slang", "grass_instance.slang",
           "grass_shape.slang", "taa.slang", "gi.slang", "atmosphere.slang", "optics.slang", "scattering.slang", "display.slang")


def build(folder, spec):
    entry, stage, source = spec
    spv = folder / f"{entry}.spv"
    subprocess.run([".cache/deps/slang/bin/slangc", folder / source, "-I", folder, "-entry", entry,
                    "-stage", stage, "-target", "spirv", "-profile", "spirv_1_6",
                    "-emit-spirv-directly", "-fvk-use-entrypoint-name", "-O3", "-o", spv],
                   check=True, stdout=sys.stderr, timeout=15)
    subprocess.run(["spirv-val", "--target-env", "vulkan1.3", spv], check=True,
                   stdout=sys.stderr, timeout=5)
    _, signature = reflect(spv, "spirv-cross")
    raw = spv.read_bytes()
    return struct.pack("<24s64sI", entry.encode(), signature.encode(), len(raw)) + raw


def source_bytes(path):
    if not path.is_file() or path.stat().st_size > 1024 * 1024:
        raise ValueError(f"Unusable Slang source {path.name}")
    return path.read_bytes()


def compile_set(source):
    # All worker processes see exactly the same include files, even if a
    # developer saves a header again half-way through this generation.
    single = source.is_file()
    directory = Path("engine/render_vk/shaders") if single else source
    files = {name: source if single and name == "composite.slang" else directory / name
             for name in SOURCES}
    snapshot = {name: source_bytes(path) for name, path in files.items()}
    with tempfile.TemporaryDirectory() as path:
        folder = Path(path)
        for name, data in snapshot.items():
            (folder / name).write_bytes(data)
        with ThreadPoolExecutor(max_workers=4) as workers:
            result = b"".join(workers.map(lambda item: build(folder, item),
                                          ENTRIES[:1] if single else ENTRIES))
    if any(source_bytes(path) != snapshot[name] for name, path in files.items()):
        raise ValueError("Source changed during compile")
    return result


if __name__ == "__main__":
    try:
        sys.stdout.buffer.write(compile_set(Path(sys.argv[1])))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"SHADER_COMPILE: {error}", file=sys.stderr)
        sys.exit(2)
