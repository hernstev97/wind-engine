"""Compare complete, unformatted placement records from independent processes."""

import hashlib
import subprocess
import sys


def capture(mode):
    return subprocess.check_output([sys.argv[1], mode], timeout=30)


first = capture("dump")
second = capture("dump")
if not first or first != second:
    sys.exit("Independent placement replays differ or are empty")
if first == capture("changed"):
    sys.exit("A changed input did not affect the replay")
print(f"two independent processes, {len(first)} identical bytes, "
      f"sha256={hashlib.sha256(first).hexdigest()}, changed input distinguished")
