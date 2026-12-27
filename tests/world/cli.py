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
          == {"play", "stop", "undo", "redo", "place", "terrain.stroke", "lake", "lake.level", "path"}, variants)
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
    # Existing replay tapes use a digest of these exact native scene bytes.
    prefix = f'{{"schema":1,"generator":1,"base_world_hash":"{base}","tick":0,'
    canonical = json.dumps(lake, sort_keys=True, separators=(",", ":"))
    check(original == (prefix + '"command_ticks":[0],"commands":[\n  ' + canonical + '\n]}\n').encode(),
          "generator 1 scene bytes changed")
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
    terrain = fixtures.parent / "terrain"
    sample = terrain / "hill_and_lake.json"
    island = terrain / "raise_island.json"
    initial = json.loads(sample.read_bytes())
    original = invoke("validate", sample, "--if-revision", "8")
    check(original["seed"] == initial["seed"] and len(set(original["mesh_hashes"])) == 4, original)
    pool = invoke("inspect", sample, "--id", "pool", "--if-revision", "8")["command"]
    check(pool["wet_band_mm"] == 430 and pool["water_level_mm"] == -660, pool)
    for token in ("-1", "8x", "4294967296", ""):
        invoke("validate", sample, "--if-revision", token, expected=2, code="INVALID_REVISION")
    for args in [("validate", sample), ("inspect", sample, "--id", "pool"),
                 ("replay", sample, "--inputs", inputs, "--ticks", "0", "--report", report)]:
        invoke(*args, "--if-revision", "7", expected=2, code="REVISION_CONFLICT")
    check(report.read_bytes() == before, "stale replay replaced its report")
    produced = []
    for index in range(2):
        save = work / f"island-{index}.json"
        result = invoke("apply", sample, island, "--out", save, "--if-revision", "8")
        check(result["revision"] == 9 and all(a != b for a, b in
              zip(result["mesh_hashes"], original["mesh_hashes"], strict=True)), result)
        reload = invoke("validate", save, "--if-revision", "9")
        for field in ("world_hash", "mesh_hashes", "revision", "seed"):
            check(reload[field] == result[field], field, reload)
        check(invoke("inspect", save, "--id", "pool")["command"] == pool, "lossy lake")
        produced.append((result["world_hash"], result["mesh_hashes"], save.read_bytes()))
    check(produced[0] == produced[1], "seeded saves diverged")
    command.write_text('{"schema":1,"id":"u","op":"undo"}')
    invoke("apply", save, command, "--if-revision", "8", expected=2, code="REVISION_CONFLICT")
    check(save.read_bytes() == produced[0][2], "stale writer modified scene")
    back = invoke("apply", save, "--command", command, "--if-revision", "9")
    check(back["revision"] == 10 and back["world_hash"] == original["world_hash"] and
          back["mesh_hashes"] == original["mesh_hashes"], "undo changed mesh")
    command.write_text('{"schema":1,"id":"r","op":"redo"}')
    again = invoke("apply", save, command, "--if-revision", "10")
    check(again["revision"] == 11 and again["world_hash"] == result["world_hash"] and
          again["mesh_hashes"] == result["mesh_hashes"], "redo changed mesh")
    base_scene, stream = work / "seed.json", work / "stream.json"
    base_scene.write_text(json.dumps({**initial, "commands": []}))
    stream.write_text(json.dumps({"schema": 1, "events": [
        {"tick": 0, "command": edit} for edit in initial["commands"] + [json.loads(island.read_bytes())]
    ]}))
    replayed = invoke("replay", base_scene, "--inputs", stream, "--ticks", "0", "--report", report,
                      "--if-revision", "0")
    check(replayed["world_hash"] == result["world_hash"] and
          replayed["mesh_hashes"] == result["mesh_hashes"], "timeline differs from apply")
    malformed = [{**pool, "level_mm": 0}, {**pool, "water_level_mm": 1},
                 {k: v for k, v in pool.items() if k != "water_level_mm"},
                 {**pool, "wet_band_mm": 0}, {**pool, "wet_band_mm": 4001},
                 {**json.loads(island.read_bytes()), "profile": "crater"},
                 {**json.loads(island.read_bytes()), "profile": "unknown"}]
    original_bytes = save.read_bytes()
    for edit in malformed:
        command.write_text(json.dumps(edit))
        invoke("apply", base_scene, command, "--out", save, expected=2)
        check(save.read_bytes() == original_bytes, "invalid edit replaced prior result")
    for value in ({"seed": -1}, {"seed": 2**32}, {"revision": 7}, {"generator": 3}):
        command.write_text(json.dumps({**initial, **value}))
        invoke("validate", command, expected=2)
    # Both processes have the same optimistic revision. Exactly one can commit.
    scene.write_bytes(sample.read_bytes())
    writers = [subprocess.Popen([binary, "apply", scene, island, "--if-revision", "8"],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
    outcomes = [json.loads(writer.communicate(timeout=30)[0]) for writer in writers]
    check(sorted(writer.returncode for writer in writers) == [0, 2] and
          {r["code"] for r in outcomes} == {"OK", "REVISION_CONFLICT"} and
          scene.read_bytes() == produced[0][2], outcomes)
    print(f"Terrain revision 8 -> 9: {original['world_hash']} -> {result['world_hash']}, "
          f"independent replay/restart matched {result['mesh_hashes']}")
    print(f"worldctl round trip {baseline} -> {expected_hash}, exit codes 0/2/3/4/5 verified")


if __name__ == "__main__":
    executable, examples, scratch = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory(dir=scratch) as root:
        run(executable.resolve(), examples.resolve(), Path(root).resolve())
