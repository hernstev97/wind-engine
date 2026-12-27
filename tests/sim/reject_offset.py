"""Require a real metric failure for a collider 50 mm below the drawn mesh."""
import re
import subprocess
import sys

result = subprocess.run([*sys.argv[1:], "--offset-50mm"], capture_output=True, text=True, timeout=30)
print(result.stdout, result.stderr)
peak = re.search(r"peak_mm=([\d.]+)", result.stdout)
if result.returncode != 3 or result.stderr.strip() != "CONTACT_MISMATCH" or not peak or float(peak[1]) < 40:
    sys.exit("Expected CONTACT_MISMATCH, exit 3 and a measured error over 40 mm")
