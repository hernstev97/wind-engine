"""Recompute a native editor review packet, retaining failed launch results."""
import json

import numpy as np
from PIL import Image

import bench_atmosphere
import bench_showcase
import bench_underwater
import check_showcase
from setup_deps import require, sha256


def read(path):
    return json.loads(path.read_text())


def measure(root):
    evidence = root / "evidence"
    suite = evidence / "verify/release"
    def tour(folder):
        return check_showcase.measure(folder, root / "source" / check_showcase.TOUR)

    replays = ((evidence / "tour", tour), (evidence / "bench", bench_showcase.measure),
               (suite / "regression", bench_atmosphere.measure), (suite / "underwater", bench_underwater.measure))
    for folder, replay in replays:
        tools = read(folder / "commands.json")["binary_sha256"]
        expected = ("wind_editor", "wind_editor_allocations") if folder.name == "tour" else (
            "rendercheck_allocations", "worldctl")
        require(tools == {name: sha256(root / "bin" / name) for name in expected}, "stale review binary")
        require(replay(folder) == read(folder / "summary.json"), f"stale summary: {folder.name}")

    rows = read(suite / "regression/summary.json")
    for scene, launches in (("showcase", read(evidence / "bench/summary.json")),
                            ("underwater", read(suite / "underwater/summary.json")["launches"])):
        rows.update({f"{scene}-{i}": row for i, row in enumerate(launches, 1)})
    require(len(rows) == 15, "missing benchmark launch")
    return {"failed_launches": sorted(k for k, row in rows.items() if not row["passed"]),
            "launches": rows}


def feedback(root):
    folder = root / "evidence/switch"
    sample = read(folder / "feedback.json")
    states, frames = [], []
    for side, scene in (("before", "robot"), ("after", "valley")):
        report = read(folder / "editor" / side / "report.json")
        cli = read(folder / (scene + ".json"))["result"]
        state = [cli["revision"], cli["world_hash"]]
        require(state == [report["revision"], report["world_hash"]] ==
                [report["visible_revision"], report["visible_world_hash"]] and report["motion_tick"] == 0,
                "stale editor readback")
        states.append(state)
        with Image.open(folder / "editor" / side / "rgb.png") as image:
            require(image.size == (1920, 1080), "wrong switch resolution")
            frames.append(np.asarray(image.convert("RGB"), dtype=np.int16)[320:900, 360:1650])
    reference = read(root / "evidence/verify/release/meshlets/hero/report.json")
    require(states == sample["editor"] == sample["cli"] and states[0] != states[1] ==
            [reference["revision"], reference["world_hash"]], "unmatched scene switch")
    pixels = int(np.any(np.abs(frames[0] - frames[1]) >= 16, axis=2).sum())
    require(pixels == sample["changed_rgb_pixels"] and pixels > 150000, "stale scene delta")
    return sample
