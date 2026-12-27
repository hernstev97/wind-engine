"""Compare complete std430 buffers and sorted IDs across fresh independent processes."""

import hashlib
import struct
import subprocess
import sys


def capture(mode):
    raw = subprocess.check_output([sys.argv[1], mode], timeout=120)
    count, visible = struct.unpack_from("<II", raw)
    end = 8 + count * 64
    if count < 100_000 or visible < 25_000 or len(raw) != end + visible * 4:
        sys.exit("Missing instances or truncated replay")
    packed, ids = raw[8:end], raw[end:]
    roots = [struct.unpack_from("<I", packed, i * 64 + 56)[0] for i in range(count)]
    selected = struct.unpack(f"<{visible}I", ids)
    if (roots != sorted(set(roots)) or tuple(sorted(set(selected))) != selected
            or not set(selected) <= set(roots)):
        sys.exit("Unsorted, duplicate or unrecognized grass IDs")
    return packed, ids


def digest(buffers):
    return hashlib.sha256(b"".join(buffers)).hexdigest()


reference = capture("dump")
expected = digest(reference)
for index in range(2, 9):
    replay = capture("dump")
    if digest(replay) != expected or replay != reference:
        sys.exit(f"Grass replay diverged in process {index}")
changed = capture("changed")
if any(a == b for a, b in zip(reference, changed, strict=True)):
    sys.exit("Changed seed failed to change both buffers")
print(f"processes=8 identical_bytes={sum(map(len, reference))} changed_seed=distinguished "
      f"instances_sha256={hashlib.sha256(reference[0]).hexdigest()} "
      f"ids_sha256={hashlib.sha256(reference[1]).hexdigest()} "
      f"combined_sha256={expected}")
