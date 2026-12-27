"""Independent byte, migration, physics and clock oracles for the CPU executable."""

from copy import deepcopy
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time


def check(ok, *detail):
    if not ok:
        raise AssertionError(detail)


def encode(data):
    return json.dumps(data, sort_keys=True, separators=(",", ":")).encode()


def fnv(data):
    value = 14695981039346656037
    for byte in data:
        value = (value ^ byte) * 1099511628211 & ((1 << 64) - 1)
    return value


def sealed(data):
    payload = encode(data)
    return encode(dict(data, fnv1a64=f"{fnv(payload):016x}",
                       sha256=hashlib.sha256(payload).hexdigest())) + b"\n"


def verify(raw):
    data = json.loads(raw)
    del data["sha256"], data["fnv1a64"]
    check(raw == sealed(data), "wrong checksum or noncanonical bytes")
    return data


def world_hash(world, active):
    base = f"fnv1a64:{fnv(b'wind/flat-64m/generator-1'):x}"
    check(world["base_world_hash"] == base, "wrong generator")
    data = (base + str(world["tick"])).encode()
    for i in active:
        data += encode(world["commands"][i]) + str(world["command_ticks"][i]).encode()
    return f"fnv1a64:{fnv(data):x}"


def invoke(*args):
    start = time.monotonic()
    proc = subprocess.Popen([sys.argv[1], *args])
    try:
        check(proc.wait(timeout=20) == 0, args, proc.returncode)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    elapsed = time.monotonic() - start
    print(f"{args[0]} pid={proc.pid} elapsed={elapsed:.3f}s", flush=True)
    return elapsed


def save(work):
    raw = Path(__file__).with_name("v1.json").read_bytes()
    terrain = Path(__file__).resolve().parents[2] / "examples/terrain"
    for name in ("hill_and_lake.json", "raise_island.json"):
        (work / name).write_bytes((terrain / name).read_bytes())
    legacy = verify(raw)
    scene = legacy["world"]
    current = dict(legacy, schema_version=2, sim_tick=scene["tick"], trails=[], fractures=[],
                   bodies=sorted(legacy["bodies"], key=lambda item: item["id"]),
                   world_hash=world_hash(scene, [0, 1]))
    good = sealed(current)
    # A retained hard link distinguishes replacement from in-place rewriting.
    source = work / "legacy.json"
    source.write_bytes(raw)
    (work / "migrated.json").hardlink_to(source)
    (work / "active.json").write_bytes(b"old")
    # Span every final-block length, including one- and two-block padding.
    for length in range(1, 65):
        variant = deepcopy(legacy)
        variant["world"]["commands"][-1]["id"] = "z" * length
        remainder = len(encode(variant)) % 64
        (work / f"block-{remainder}").write_bytes(sealed(variant))
    flip = good.replace(b"18364758544493064720", b"18364758544493064721")
    check(sum((a ^ b).bit_count() for a, b in zip(good, flip, strict=True)) == 1, "bad fixture")
    cases = {
        "flip": flip,
        "truncated": good[:len(good) // 2],
        "lf": good[:-1],
        "v999": sealed(dict(current, schema_version=999)),
        "fnv": encode(dict(json.loads(good), fnv1a64="0" * 16)) + b"\n",
        "sha": encode(dict(json.loads(good), sha256="0" * 64)) + b"\n",
        "legacy-sha": encode(dict(json.loads(raw), sha256="0" * 64)) + b"\n",
        "missing": sealed({k: v for k, v in current.items() if k != "seed"}),
        "unknown": sealed(dict(current, unknown=0)),
        "duplicate-key": good.replace(b'"active":true', b'"active":true,"active":true'),
        "base": sealed(dict(current, world=dict(scene, base_world_hash="fnv1a64:0"))),
        "partial-terrain": sealed(dict(current, world=dict(scene, seed=7))),
        "stale-terrain": sealed(dict(current, world=dict(scene, seed=7, revision=3))),
        "unknown-terrain": sealed(dict(current, world=dict(scene, seed=7, revision=4, extra=0))),
        "legacy-terrain": sealed(dict(legacy, world=dict(scene, seed=7, revision=4))),
        "time": sealed(dict(current, sim_tick=124)),
        "fingerprint": sealed(dict(current, world_hash="fnv1a64:0")),
        "duplicate-id": sealed(dict(current, bodies=current["bodies"] * 2)),
        "duplicate-plank": sealed(dict(current, fractures=[
            dict(tick=1, plank=1, body_id=7), dict(tick=2, plank=1, body_id=42)])),
        "duplicate-cell": sealed(dict(current, trails=[[1, 0], [1, 1]])),
        "missing-body-id": sealed(dict(current, fractures=[dict(tick=1, plank=1, body_id=77)])),
        "depth": b"[" * 50 + b"]" * 50,
        "oversized": bytes(8 * 1024 * 1024 + 1),
    }
    for key, value in [("nan", 0x7fc00000), ("overflow", 1 << 32), ("missing-body", None)]:
        bad = deepcopy(current)
        if value is None:
            del bad["bodies"][0]["active"]
        else:
            bad["bodies"][0]["position_bits"][1] = value
        cases[key] = sealed(bad)
    for name, data in cases.items():
        (work / name).write_bytes(data)
    invoke("save", work)
    island = verify((work / "island.json").read_bytes())
    hill = json.loads((terrain / "hill_and_lake.json").read_bytes())
    edit = json.loads((terrain / "raise_island.json").read_bytes())
    check(island["seed"] == legacy["seed"] and island["world"]["seed"] == hill["seed"]
          and island["world"]["revision"] == 9 and island["world"]["generator"] == 2
          and island["world"]["commands"] == hill["commands"] + [edit],
          "terrain revision, session seed or world seed lost")
    check(source.read_bytes() == raw and (work / "migrated.json").read_bytes() == good,
          "migration changed v1 or lost state")
    active = dict(current, trails=[[3, 0x3d000000], [99, 0x3e000000]],
                  fractures=[dict(tick=98, plank=1, body_id=42), dict(tick=123, plank=4, body_id=7)])
    check((work / "active.json").read_bytes() == sealed(active), "damaged active save")
    check(not list(work.glob(".wind-*")), "temporary file leaked")
    check(all((work / name).read_bytes() == data for name, data in cases.items()),
          "rejection changed original bytes")
    print("Independent migration bytes and both checksums match. v2 SHA-256",
          hashlib.sha256(good).hexdigest())


def decode(word):
    return struct.unpack(">f", word.to_bytes(4, "big"))[0]


def check_cameras(samples, views):
    check(len(samples) == 300, "missing samples")
    for tick, sample in enumerate(samples, 1):
        rig = sample["rig"]
        check(tick == sample["tick"] == rig["sim_tick"] and rig["ticks_per_second"] == 60 and
              rig["sim_time_ns"] == tick * 10**9 // 60 and rig["up_axis"] == "Z", tick, rig)
        poses = rig["views"]
        check([p["name"] for p in poses] == ["player", "observer", "overview"], "order")
        check(poses[0]["target_mm"] == poses[1]["target_mm"], "different follow targets")
        for pose in poses:
            eye, target = pose["eye_mm"], pose["target_mm"]
            check(len(eye) == len(target) == 3 and eye[:2] != target[:2] and
                  all(type(n) is int and abs(n) <= 100000 for n in eye + target) and
                  type(pose["vertical_fov_deg"]) is int and 5 <= pose["vertical_fov_deg"] <= 140,
                  "bad capture pose", pose)
    last = samples[-1]["rig"]["views"]
    check(views == {"schema": 1, "views": [
        {k: pose[k] for k in ("eye_mm", "target_mm", "vertical_fov_deg")} for pose in last]},
        "capture schema mismatch")


def processes(work, loaded=False):
    original = work / "recording.json"
    invoke("record-loaded" if loaded else "record", original)
    button = 267 if loaded else 23
    tape = verify(original.read_bytes())
    check(tape["start_seed"] == 0xfedcba9876543210 and tape["start_tick"] == 0 and
          len(tape["events"]) == 300 and
          [i for i, event in enumerate(tape["events"]) if event["input_bits"]] == [button],
          "incorrect tape header, count or button tick")

    def play(label, source):
        directory = work / label
        directory.mkdir()
        elapsed = invoke("play", source, directory)
        check(elapsed < 5, "CPU replay exceeded 5 s")
        trace = (directory / "trace.jsonl").read_bytes()
        samples = [json.loads(line) for line in trace.splitlines()]
        check_cameras(samples, json.loads((directory / "views.json").read_bytes()))
        raw = (directory / "end.json").read_bytes()
        state = verify(raw)
        body = state["bodies"][0]
        commands = [json.loads(e["command_payload"]) for e in verify(source.read_bytes())["events"]
                    if e["command_payload"]]
        check(tape["start_world_hash"] == world_hash(dict(state["world"], tick=0), [0]) and
              state["seed"] == tape["start_seed"] and
              state["world_hash"] == world_hash(state["world"], [0, 1, 2, 3]) and
              state["world"]["commands"][1:] == commands and
              state["sim_tick"] == state["world"]["tick"] == 300 and
              state["world"]["command_ticks"] == [0, 1, 2, 60, 90, 150] and
              body["position_bits"] + body["velocity_bits"] == samples[-1]["bits"][:6],
              "end save disconnected from world or Jolt trace")
        print(label, "world", state["world_hash"], "end", json.loads(raw)["sha256"],
              "trace", hashlib.sha256(trace).hexdigest(), "final bits", samples[-1]["bits"])
        return trace, raw, samples

    trace, raw, samples = play("first", original)
    other_trace, other_raw, _ = play("second", original)
    check((trace, raw) == (other_trace, other_raw), "independent processes diverged")
    # Change exactly one event, recompute both digests and execute again.
    for index, name in [(button, "button"), (0, "command")]:
        altered = deepcopy(tape)
        event = altered["events"][index]
        if name == "button":
            event["input_bits"] ^= 1
        else:
            event["command_payload"] = event["command_payload"].replace("-9000,", "-9600,")
        check(sum(a != b for a, b in zip(altered["events"], tape["events"], strict=True)) == 1,
              "mutation must change exactly one event")
        source = work / f"{name}.json"
        source.write_bytes(sealed(altered))
        _, changed_raw, changed = play(name, source)
        before, after = json.loads(raw), json.loads(changed_raw)
        check(before["fnv1a64"] != after["fnv1a64"] and before["sha256"] != after["sha256"] and
              samples[-1]["bits"][:3] != changed[-1]["bits"][:3], "mutation ignored", name)
        if name == "button":
            check(before["world_hash"] == after["world_hash"] and
                  samples[:button] == changed[:button] and
                  samples[-1]["bits"][3:6] != changed[-1]["bits"][3:6] and
                  changed[-1]["bits"][3:7] == [0, 0, 0, 0] and
                  any(row["bits"][7] for row in changed), "no physical button effect")
        else:
            check(before["world_hash"] != after["world_hash"], "command had no world effect")
    if loaded:
        check(any(row["bits"][7] for row in samples) and samples[266]["bits"][6] == 0 and
              samples[267]["bits"][6] == 1 and
              abs(decode(samples[-1]["bits"][5]) + 33 * 9.81 / 60) < 1e-5,
              "no contact, sleep and free fall on loaded release")
    else:
        check(not any(row["bits"][7] for row in samples) and
              sum(row["bits"][8] for row in samples) > 100 and
              decode(samples[-1]["bits"][0]) - decode(samples[0]["bits"][0]) > 3 and
              decode(samples[-1]["bits"][3]) > 1, "sphere did not roll down the terrain")
    print("300 bit-identical Jolt and camera frames. Both single-event mutations distinguished.")


if __name__ == "__main__":
    suite = {"save": save, "processes": processes,
             "loaded_release": lambda directory: processes(directory, loaded=True)}[sys.argv[2]]
    if len(sys.argv) == 4:
        output = Path(sys.argv[3])
        output.mkdir()
        suite(output)
    else:
        with tempfile.TemporaryDirectory() as folder:
            suite(Path(folder))
