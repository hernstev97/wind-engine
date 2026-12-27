"""Exercise the linked CPU executable, including save failure and process restart."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile


def check(ok, *context):
    if not ok:
        raise AssertionError(context)


def fingerprint(text):
    value = 14695981039346656037
    for byte in text.encode("utf-8"):
        value = (value ^ byte) * 1099511628211 & ((1 << 64) - 1)
    return f"fnv1a64:{value:x}"


def run(binary, fixtures, work):
    def invoke(*args, expected=0, code=None):
        proc = subprocess.run(
            [binary, *args], cwd=work, capture_output=True, timeout=30, check=False
        )
        check(proc.returncode == expected, args, proc.returncode, proc.stderr, proc.stdout)
        check(len(proc.stdout.splitlines()) == 1, args, proc.stdout)
        result = json.loads(proc.stdout)
        required = {"schema", "status", "code", "exit_code", "file", "pointer", "op_id",
                    "tick", "world_hash", "elapsed_ms"}
        check(required <= result.keys() and result["schema"] == 1, result)
        check(result["exit_code"] == expected and result["elapsed_ms"] >= 0, result)
        check(result["status"] == ("error" if expected else "ok"), result)
        check(code is None or result["code"] == code, code, result)
        check(bool(proc.stderr) == bool(expected), args, proc.stderr)
        return result

    invoke(expected=2, code="USAGE")
    invoke("apply", "missing.json", "--command", expected=2, code="USAGE")
    invoke("validate", "missing.json", expected=5, code="MISSING_FILE")
    schema = invoke("schema", "--json")["contract"]["$defs"]
    variants = schema["command"]["oneOf"]
    check({v["properties"]["op"]["const"] for v in variants}
          == {"play", "stop", "undo", "redo", "place", "terrain.stroke", "lake", "path"}, variants)
    check(all(v["additionalProperties"] is False for v in variants), variants)

    scene = work / "scene.json"
    initial = (fixtures / "empty.json").read_bytes()
    scene.write_bytes(initial)
    baseline = invoke("validate", scene)["world_hash"]
    base = fingerprint("wind/flat-64m/generator-1")
    check(baseline == fingerprint(base + "0"), baseline)
    command = work / "edit.json"
    command.write_bytes((fixtures / "lake.json").read_bytes())
    lake = json.loads(command.read_bytes())
    next_scene = work / "edited.json"
    result = invoke("apply", scene, "--command", command, "--out", next_scene)
    expected_hash = fingerprint(base + "0" + json.dumps(lake, sort_keys=True, separators=(",", ":")) + "0")
    check(result["world_hash"] == expected_hash and result["op_id"] == lake["id"], result)
    check(scene.read_bytes() == initial, "Source overwritten by --out")
    inspected = invoke("inspect", next_scene, "--id", lake["id"])
    check(inspected["command"] == lake and inspected["world_hash"] == expected_hash, inspected)

    original = next_scene.read_bytes()
    invoke("apply", next_scene, command, expected=2, code="DUPLICATE_ID")
    check(next_scene.read_bytes() == original, "Duplicate ID changed the source")
    invoke("apply", scene, "--command", command, "--out", command, expected=2, code="OUTPUT_CONFLICT")
    check(json.loads(command.read_bytes()) == lake, "Command file overwritten")
    rejected = [
        b'{"schema":1,"id":"x","op":"play","id":"y"}',
        b'{"schema":1,"id":"x","op":"play","a/b~":false}',
        b'{"schema":1,"id":"x","op":"play"}\x00{}',
        b'{"schema":1,"id":"x","op":"play\xff"}',
        b'[' * 64 + b']' * 64,
        json.dumps({**lake, "radius_mm": 1.5}).encode(),
        json.dumps({**lake, "level_mm": 32001}).encode(),
        json.dumps({**lake, "falloff": "unsupported"}).encode(),
        json.dumps({**lake, "center_mm": [True, 1]}).encode(),
        json.dumps({**lake, "center_mm": [0, 0, 0]}).encode(),
        json.dumps({**lake, "schema": 2}).encode(),
    ]
    for content in rejected:
        command.write_bytes(content)
        failure = invoke("apply", scene, "--command", command, "--out", next_scene, expected=2)
        if b"a/b~" in content:
            check(failure["pointer"] == "/a~1b~0", failure)
        check(next_scene.read_bytes() == original and scene.read_bytes() == initial, content)

    command.write_bytes(b" " * (4 * 1024 * 1024 + 1))
    invoke("apply", next_scene, command, expected=4, code="INPUT_BUDGET")
    check(next_scene.read_bytes() == original, "Oversized input changed the source")
    command.write_text('{"schema":1,"id":"undo-01","op":"undo"}')
    invoke("apply", scene, command, expected=3, code="NO_UNDO")
    check(scene.read_bytes() == initial, "Failed undo changed the source")
    old_inode = next_scene.stat().st_ino
    check(invoke("apply", next_scene, command)["world_hash"] == baseline, "Undo hash")
    check(next_scene.stat().st_ino != old_inode, "Expected atomic replacement")
    invoke("inspect", next_scene, "--id", lake["id"], expected=2, code="ID_NOT_ACTIVE")
    command.write_text('{"schema":1,"id":"redo-01","op":"redo"}')
    check(invoke("apply", next_scene, command)["world_hash"] == expected_hash, "Redo hash")
    check(invoke("validate", next_scene)["world_hash"] == expected_hash, "Restart hash")

    destination = work / "directory"
    destination.mkdir()
    invoke("apply", scene, "--command", fixtures / "lake.json", "--out", destination,
           expected=5, code="WRITE_FAILED")
    check(destination.is_dir() and not list(work.glob(".wind-*")), "Leaked partial save")

    inputs = fixtures / "inputs.json"
    report = work / "report.json"
    replay = invoke("replay", next_scene, "--inputs", inputs, "--ticks", "600", "--report", report)
    check(json.loads(report.read_bytes()) == replay and replay["tick"] == 600
          and not replay["playing"] and replay["world_hash"] != expected_hash, replay)
    before = report.read_bytes()
    invoke("replay", next_scene, "--inputs", inputs, "--ticks", "-1", "--report", report,
           expected=2, code="INVALID_TICK")
    check(report.read_bytes() == before, "Invalid replay overwrote the report")
    invoke("replay", next_scene, "--inputs", inputs, "--ticks", "600", "--report", next_scene,
           expected=2, code="OUTPUT_CONFLICT")
    print(f"worldctl round trip {baseline} -> {expected_hash}, exit codes 0/2/3/4/5 verified")


if __name__ == "__main__":
    executable, examples, scratch = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory(dir=scratch) as root:
        run(executable.resolve(), examples.resolve(), Path(root).resolve())
