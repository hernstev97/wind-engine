"""Embed validated SPIR-V so binaries work from any working directory."""

from pathlib import Path
import struct
import sys

entry, source, output = sys.argv[1:]
words = [f"0x{v:08x}U" for v, in struct.iter_unpack("<I", Path(source).read_bytes())]
Path(output).write_text(
    "#pragma once\n#include <array>\n#include <cstdint>\nnamespace wind::spirv {\n"
    f"inline constexpr std::array<std::uint32_t, {len(words)}> {entry} = {{\n"
    + ",\n".join(", ".join(words[i:i+8]) for i in range(0, len(words), 8))
    + "\n};\n}\n"
)
