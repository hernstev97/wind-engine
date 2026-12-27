"""Compile one Slang entry, validate SPIR-V, and reflect the *emitted* module."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def reflect(spv, reflector):
    raw = json.loads(subprocess.check_output([reflector, spv, "--reflect"]))
    types = raw.pop("types", {})

    def stable(value):
        # Numeric SPIR-V ids change with optimization. Preserve the actual nested
        # type, offsets, strides, image formats, workgroup and descriptor sets.
        if isinstance(value, dict):
            return {k: stable(types[v] if k == "type" and isinstance(v, str) and v in types else v)
                    for k, v in value.items()}
        if isinstance(value, list):
            return [stable(x) for x in value]
        return value

    layout = stable(raw)
    for name in ("ssbos", "ubos", "images", "separate_images", "separate_samplers"):
        if name in layout:
            layout[name].sort(key=lambda slot: (slot["set"], slot["binding"]))
    encoded = json.dumps(layout, sort_keys=True, separators=(",", ":")).encode()
    return layout, hashlib.sha256(encoded).hexdigest()


def compile_entry(source, stage, entry, spv, compiler, validator, reflector="spirv-cross"):
    subprocess.run([compiler, source, "-I", "engine/render_vk/shaders", "-entry", entry,
                    "-stage", stage, "-target", "spirv", "-profile", "spirv_1_6",
                    "-emit-spirv-directly", "-fvk-use-entrypoint-name", "-O3", "-o", spv],
                   check=True, stdout=sys.stderr)
    subprocess.run([validator, "--target-env", "vulkan1.3", spv], check=True, stdout=sys.stderr)
    return reflect(spv, reflector)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--reload":
        # The editor owns the read end of this pipe. Failed compiles publish no bytes.
        with tempfile.TemporaryDirectory() as tmp:
            spv = Path(tmp) / "compose.spv"
            _, signature = compile_entry(Path(sys.argv[2]).resolve(), "compute", "composeMain",
                                         spv, ".cache/deps/slang/bin/slangc", "spirv-val")
            sys.stdout.buffer.write(signature.encode("ascii") + spv.read_bytes())
        return
    source, stage, entry, output, header, compiler, validator, reflector = sys.argv[1:]
    spv = Path(output)
    spv.parent.mkdir(exist_ok=True, parents=True)
    layout, signature = compile_entry(source, stage, entry, spv, compiler, validator, reflector)
    spv.with_suffix(".json").write_text(json.dumps({"sha256": signature, "layout": layout}, indent=2) + "\n")
    words = [f"0x{v:08x}U" for v, in struct.iter_unpack("<I", spv.read_bytes())]
    Path(header).write_text(
        "#pragma once\n#include <array>\n#include <cstdint>\nnamespace wind::spirv {\n"
        f'inline constexpr char {entry}_signature[] = "{signature}";\n'
        f"inline constexpr std::array<std::uint32_t, {len(words)}> {entry} = {{\n"
        + ",\n".join(", ".join(words[i:i+8]) for i in range(0, len(words), 8))
        + "\n};\n}\n"
    )


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"SHADER_COMPILE: {error}", file=sys.stderr)
        sys.exit(2)
