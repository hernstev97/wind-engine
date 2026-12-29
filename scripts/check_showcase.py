#!/usr/bin/env python3
"""Exercise the five editor scenes in one device lifetime, or replay the evidence offline."""
import argparse
import json
from pathlib import Path

import numpy as np

from editor_layout import inspect_layout
from editor_window import Proof, check, decoded, safe_gpu, save, sha
from headless_window import audit_native_tests

SCENES = ("showcase", "rapids", "valley", "underwater", "editor")
TOUR = Path("examples/showcase/tour.json")
SIZES = (720, 1080)


def read(path):
    return json.loads(path.read_text())


def verify(folder, height, tour=TOUR):
    report = read(folder/"report.json")
    safe_gpu(report)
    layout = inspect_layout(folder/"layout.json")
    check(layout["clipped"] == 0 and layout["height"] == height and
          report["preview_cycles"] == 4 and report["render_target"] == "offscreen", "Incomplete tour")
    rows = [json.loads(line) for line in (folder/"events.jsonl").read_text().splitlines()]
    check([r["input"] for r in rows] == read(tour)["events"] and rows[-1]["frame"]+1 == layout["frames"]
          and all(r["code"] == r["action_code"] == "OK" for r in rows), "Missed editor action")
    frames = read(folder/"layout.json")["frames"]
    shots = {}
    previous = generation = 0
    switches = []
    for row in rows:
        event = row["input"]
        check(all(row.get(k) == v for k, v in event.get("expect", {}).items()),
              f"Unmatched control receipt: {event}")
        if "widget" in event:
            check(row["widget"] == event["widget"] and row["widget_id"] and
                  any(w["activated"] and not w["disabled"] and w["id"] == row["widget_id"]
                      for f in frames[previous+1:row["frame"]+1] for p in f["panels"] for w in p["widgets"]),
                  f"Missing widget activation: {event}")
        if row["action"] == "switch_scene":
            generation += 1
            switches.append(row["scene_name"])
        check(row["generation"] == generation and row["frame"] > previous, "Stale frame or generation")
        previous = row["frame"]
        if "capture" in event:
            key = event["capture"]
            check(read(folder/key/"report.json") == row, f"Stale readback: {key}")
            shots[key] = row
    if "meadow-camera" in shots:
        # Fixed gallery views have no writable preset path, even on the editable meadow.
        camera = frames[shots["meadow-camera"]["frame"]]
        labels = {w["label"] for panel in camera["panels"] for w in panel["widgets"]}
        check({"1", "2", "3", "KAMERAS"} <= labels and "Ansicht speichern" not in labels,
              "Invalid gallery camera panel")
    cycle = ["rapids", "valley", "showcase"]
    check(switches == [*SCENES[1:], "showcase"] + cycle*5, "Incorrect scene order")
    # Two warm cycles touch both in-flight slots, all maps and UI font pages.
    # Compare like-for-like display frames, outside the transfer/readback allocations.
    stable = [r for r in rows if r["event"] == "wait" and r["generation"] > 11]
    check([r["scene_name"] for r in stable] == cycle*3, "Missing repeated scene samples")
    usage = {}
    for scene in cycle:
        pairs = [(r["allocation_bytes"], r["vram_used_bytes"]) for r in stable if r["scene_name"] == scene]
        check(min(pairs[0]) > 0 and len(set(pairs)) == 1, f"VRAM changed in {scene}: {pairs}")
        usage[scene] = [list(pair) for pair in pairs]
    hashes = {}
    for key, name in zip(("hero", *SCENES[1:], "back"), (*SCENES, "showcase"), strict=True):
        image = decoded(folder/key/"scene.png")
        check(image.shape == (height, height*16//9, 3) and np.std(image) > 10 and
              shots[key]["scene_name"] == name and shots[key]["gi_pixels"] > 1000, f"Empty scene: {name}")
        hashes[key] = sha(folder/key/"scene.png")
    check(len(set(list(hashes.values())[:5])) == 5 and hashes["back"] != hashes["editor"], "Repeated frame")
    for key in ("hero", "rapids", "back", "return"):
        r = shots[key]
        ids = np.fromfile(folder/key/"id.u32.bin", "<u4")
        check(r["particles"] == 250000 and r["foam_pixels"] > 100 and
              r["falls_pixels"] == np.count_nonzero(ids == 9) > 1000 and
              r["spray_pixels"] == np.count_nonzero(ids == 10) > 100, f"Inactive water: {key}")
        if key != "rapids":
            check(np.count_nonzero(ids == 7) > 500 and np.count_nonzero(ids == 5) > 100 and
                  r["grass"]["valid"] >= 100000 and r["hiz_enabled"] and r["meshlets"]["triangles"] > 0,
                  "Missing robot, grass or meshlets")
    # Older frozen tours predate the isolated foam plane. The exact tour
    # input above determines whether the off/on readback pair is required.
    if "restored-foam" in shots:
        for key in ("hero", "rapids", "no-foam", "restored-foam"):
            ids = np.fromfile(folder/key/"id.u32.bin", "<u4")
            foam = decoded(folder/key/"foam.png")[:, :, 0].ravel()
            count = int(np.count_nonzero(foam))
            check(foam.size == ids.size and not foam[ids != 2].any() and
                  count == shots[key]["foam_pixels"] and (count == 0 if key == "no-foam" else count > 100),
                  f"Invalid visible foam: {key}")
    check(shots["no-falls"]["falls_pixels"] == shots["no-gi"]["gi_pixels"] == 0 and
          not shots["no-foam"]["foam"] and shots["sun"]["sun_elevation_deg"] != shots["lights"]["sun_elevation_deg"]
          and shots["sun-river"]["sun_elevation_deg"] != shots["rapids"]["sun_elevation_deg"],
          "Light or river controls did not reach the renderer")
    check(shots["valley"]["meshlets"]["source_triangles"] == 5822716 and shots["valley"]["hiz_enabled"]
          and not shots["no-hiz"]["hiz_enabled"] and shots["clusters"]["meshlet_debug"] and
          sha(folder/"clusters/scene.png") != hashes["valley"], "Missing valley or visibility controls")
    check(shots["fly"]["camera_pose"]["target_m"] != shots["look"]["camera_pose"]["target_m"] and
          shots["underwater"]["grass"]["valid"] >= 102000, "Missing camera rotation or bank")
    for key, moved in (("hero", "fly"), ("rapids", "river-fly"), ("valley", "valley-fly"),
                       ("underwater", "dive"), ("editor", "meadow-fly")):
        check(np.linalg.norm(np.subtract(shots[key]["camera_pose"]["eye_m"],
                                         shots[moved]["camera_pose"]["eye_m"])) > .2, f"Stationary: {key}")
    for key in ("pool", "river-pool", "dive", "snell"):
        r = shots[key]
        check(r["camera_pose"]["eye_m"][2] < r["water_level_m"], f"Camera above water: {key}")
    check(shots["surface"]["camera_pose"]["eye_m"][2] > shots["surface"]["water_level_m"], "Cannot surface")
    optics = {}
    for key in ("pool", "snell"):
        ids = np.fromfile(folder/key/"id.u32.bin", "<u4")
        bits = np.fromfile(folder/key/"water-optics.u32.bin", "<u4")
        underside = (ids == 2) & ((bits & (1 << 26)) != 0)
        air = (bits & (1 << 27)) != 0
        tir = underside & ~air & (((bits >> 8) & 255) == 255) & ((bits >> 31) != 0)
        counts = [int((underside & air).sum()), int(tir.sum())]
        check(counts == [shots[key]["transmitted_pixels"], shots[key]["tir_hit_pixels"]]
              and min(counts) > 10000, f"Missing Snell window or total reflection: {key}")
        optics[key] = counts
    if "pool-off" in shots:
        for key in ("pool", "pool-off", "pool-on", "river-pool"):
            ids = np.fromfile(folder/key/"id.u32.bin", "<u4")
            flags = np.fromfile(folder/key/"water-optics.u32.bin", "<u4")
            underside = (ids == 2) & ((flags & (1 << 26)) != 0)
            sheet = underside & ((flags & (1 << 24)) != 0)
            count = int(sheet.sum())
            check(not (sheet & ((flags & (1 << 27)) == 0)).any() and
                  count == shots[key]["refracted_falls_pixels"] and
                  (count == 0 if key == "pool-off" else count > 1000),
                  f"Incorrect waterfall transmission: {key}")
            check(not (ids == 10).any(), f"Airborne spray in submerged view: {key}")
        check(shots["pool"]["camera_pose"] == shots["pool-off"]["camera_pose"] ==
              shots["pool-on"]["camera_pose"], "Submerged control moved")
    for actor in ("showcase", "valley", "underwater", "editor"):
        start, end = shots[actor+"-start"], shots[actor+"-run"]
        check(start["playing"] and end["character"] == "robot" and
              np.linalg.norm(np.subtract(start["robot_position_m"], end["robot_position_m"])) > .1 and
              [r["action"] for r in rows if r["scene_name"] == actor and r["action"].startswith("mouse_")]
              == ["mouse_capture", "mouse_release"], f"Missing play control: {actor}")
    return dict(layout=layout, hashes=hashes, optics=optics, switches=generation, steady_bytes=usage,
                peak_bytes=report["vram_peak_bytes"], sync_errors=report["sync_errors"])


class Gallery(Proof):
    def binaries(self):
        return {name: sha(self.bin/name) for name in ("wind_editor", "wind_editor_allocations")}

    def collect(self):
        for args in (("--scene", "missing"), ("--rapids", "--showcase"), ("--scene", "rapids", "--grass"),
                     ("examples/editor/scene.json", "--scene", "editor")):
            error = self.run("wind_editor", "--headless", *args, "--script", TOUR, "--out",
                             self.out/"invalid", expected=2, code="INVALID_INPUT")
            check(not error["device"], "Invalid scene initialized Vulkan")
        for height in SIZES:
            folder = self.out/str(height)
            self.run("wind_editor", "--headless", "--validate", "--height", height, "--script", TOUR,
                     "--out", folder, timeout=300)
            verify(folder, height)
        script = self.out/"steady.json"
        save(script, {"schema": 1, "events": [{"event": "wait", "frames": 160}]})
        for name in SCENES:
            opts = ["--"+name] if name in ("showcase", "rapids") else ["--scene", name]
            self.run("wind_editor_allocations", "--headless", *opts, "--script", script,
                     "--out", self.out/name, timeout=60)


def measure(root, tour=TOUR):
    data = {str(h): verify(root/str(h), h, tour) for h in SIZES}
    heap = {}
    for name in SCENES:
        row = read(root/name/"report.json")
        safe_gpu(row, False)
        heap[name] = row["editor_heap"]
        check(row["scene_name"] == name and heap[name] == {"frames": 101, "calls": 0}, f"Heap calls: {name}")
    return dict(tours=data, heap=heap)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--out", type=Path)
    mode.add_argument("--check", type=Path)
    args = parser.parse_args()
    if args.out:
        if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
            parser.error("Choose a fresh output directory under runs/")
        audit_native_tests(args.out)
        proof = Gallery(args.out, Path("build/release/bin"))
        try:
            proof.collect()
        finally:
            proof.finish()
        save(args.out/"summary.json", measure(args.out))
    else:
        audit = read(args.check/"desktop.json")
        check(audit["new_wind_windows"] == audit["launcher_exit"] == 0 and audit["during_samples"] and
              audit["sources"] and audit["backend"] == "native", "Missing native desktop audit")
        check(read(args.check/"summary.json") == measure(args.check), "Stale tour summary")
    print("PASS", args.out or args.check)


if __name__ == "__main__":
    main()
