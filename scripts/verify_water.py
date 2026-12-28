#!/usr/bin/env python3
"""Verify the lake from scene-linear probes, native editor frames and moving 1080p gameplay."""

import argparse
from pathlib import Path
import subprocess as sp
import sys
import time

from check_water_evidence import measurements, timings
from editor_shaders import ENTRIES
from editor_window import Proof, check, save, sha
from grass_bench import FILM, PLAY, SCENE as MEADOW
from headless_window import audit_native_tests
from shader import compile_entry
from terrain_pixels import SCENE as HILL, VIEWS as HILL_VIEWS
from verify_grass import inspect
from verify_headless import fixed, preflight
from water_compare import compare
from water_editor import clip, edits, feedback, glints, parity
from water_pixels import EXAMPLE, SCENE, SUNK, View, footprint, read

PLAYBACK = Path("examples/bridge/play.json")


class WaterProof(Proof):
    def binaries(self):
        return {**super().binaries(), "rendercheck_allocations": sha(self.bin/"rendercheck_allocations")}

    def lake(self, label, *extra, cameras="views", tick=244):
        root = self.out/label
        # WIND-9 checks a planar optical interface, including with a sunk load.
        # Isolate that pass from contact normals. Live interactions use check_wading.py.
        report, _ = self.capture(SCENE, root, "--views", EXAMPLE/(cameras+".json"),
                                 "--inputs", PLAYBACK, *SUNK, "--water-probe", "--no-contact-waves", *extra, tick=tick)
        check(report["samples"] == (1 if "--single-sample" in extra else 4) and
              report["motion_tick"] == tick and report["validate_sync"] and report["grass_path"] == "indirect"
              and all(v["grass"]["valid"] >= 100000 for v in report["views"]),
              "Missing active motion, samples, validation or grass")
        return root


def shader(proof):
    name, stage, source = next(e for e in ENTRIES if e[0] == "waterMain")
    spirv = proof.out/"waterMain.spv"
    layout, signature = compile_entry(Path("engine/render_vk/shaders")/source, stage, name, spirv,
                                      ".cache/deps/slang/bin/slangc", "spirv-val")
    save(proof.out/"waterMain.json", layout)
    code = spirv.read_bytes()
    check(all(code in (proof.bin/tool).read_bytes() for tool in
              ("wind_editor", "rendercheck", "rendercheck_allocations")), "Stale embedded water shader")
    return dict(spirv_sha256=sha(spirv), layout_signature=signature)


def pilot(proof):
    for bad in (("--ball-mass-kg", 0), ("--timber-kg-m3", 20001), ("--benchmark", "--water-probe"),
                ("--benchmark", "--single-sample"), ("--return-trip",)):
        report = proof.run("rendercheck", "capture", SCENE, *bad, expected=2, code="INVALID_INPUT")
        check(not report["device"], "Bad water input initialized graphics")
    invalid = {"event": "drag", "continuous": True, "points": [[100, 30], [110, 30]]}
    fixed(proof, "bad-brush", {"schema": 1, "events": [invalid]}, expected=2, code="INVALID_SCRIPT")
    main = proof.lake("lake")
    gate = preflight(proof, "preflight", main, "--view", 0, "--view", 1, "--view", 2,
                     "--require-id", 2, "--min-pixels", 45000)
    dry = proof.lake("dry", "--no-water")
    negative = preflight(proof, "negative", dry, "--view", 2, "--require-id", 2,
                         "--min-pixels", 45000, expected=3)
    check(read(dry)["water"] is False and all(v["water_pixels"] == 0 for v in read(dry)["views"]),
          "Dry negative still contains water")
    report = read(main)
    check(all(report[key] for key in ("gtao", "agx", "shadows", "refraction", "reflections",
                                     "wind", "caustics", "meniscus", "absorption", "water")),
          "Inactive water feature")
    view = View(main/"view-2")
    rays, _ = footprint(view.op, view.upper, view.opaque)
    check(rays["accepted"] > 200000, "No active refraction")
    return dict(visible=gate["views"], disabled=negative["failed"], depth_guard=rays,
                shader=shader(proof))


def optics(proof):
    for name in ("absorption", "refraction", "caustics", "meniscus"):
        proof.lake("no-"+name, "--no-"+name)
    for key, flags in (("msaa", ()), ("single", ("--single-sample",))):
        proof.lake(key, *flags, cameras="optics", tick=180)
        proof.lake(key+"-straight", *flags, "--no-refraction", cameras="optics", tick=180)
    proof.lake("detail", cameras="detail")
    proof.lake("bank-dry", "--no-water", cameras="detail")
    proof.lake("no-mirror", "--no-reflections", cameras="detail")
    proof.lake("calm", "--no-wind")
    proof.lake("calm-detail", "--no-wind", cameras="detail")
    proof.lake("sky", "--no-wind", "--no-reflections", cameras="detail")
    for key, tick, flags in (("glints", 244, ()), ("breeze", 276, ()),
                             ("quiet", 244, ("--no-wind",)), ("still", 276, ("--no-wind",))):
        proof.lake(key, *flags, cameras="optics", tick=tick)
    proof.lake("matte", "--no-specular", cameras="optics")
    proof.lake("later", tick=276)
    proof.lake("later-off", "--no-caustics", tick=276)
    proof.lake("low", "--sun-deg", 3)
    proof.lake("low-off", "--no-caustics", "--sun-deg", 3)
    proof.capture(HILL, proof.out/"terrain", "--views", HILL_VIEWS)
    result = measurements(proof.out)
    controls = {"water": ("lake", "dry", 2), "absorption": ("lake", "no-absorption", 2),
                "refraction": ("lake", "no-refraction", 2), "caustics": ("lake", "no-caustics", 2),
                "meniscus": ("lake", "no-meniscus", 2), "reflection": ("calm-detail", "sky", 1),
                "wind": ("glints", "quiet", 0), "glints": ("glints", "matte", 0)}
    result["changed"] = {}
    for key, (a, b, index) in controls.items():
        path = f"view-{index}/rgb.png"
        result["changed"][key] = inspect(proof, key, proof.out/a/path, proof.out/b/path)
    return result


def gameplay(proof):
    root = proof.out/"gameplay"
    root.mkdir()
    for index in range(4):
        for grass in (False, True):
            validated = index == 0
            flags = (["--grass"] if grass else []) + (["--validate"] if validated else [])
            name = f"{index}-{'grass' if grass else 'bare'}"
            report = proof.run("rendercheck_allocations", "capture", MEADOW, "--views", FILM,
                               "--inputs", PLAY, "--tick", 0, "--no-crossings", "--benchmark",
                               "--return-trip", *flags, timeout=90)
            save(root/(name+".json"), report)
    data = timings(root)
    for row in data:
        print(row["name"], round(row["fps"], 1), "FPS, GPU", round(row["gpu_p95_ms"], 3),
              "ms, lake", round(row["water_p95_ms"], 3), "ms", flush=True)
    save(root/"summary.json", data)
    return data


def verify(proof, quick, comparisons):
    data = dict(schema=1, pilot=pilot(proof))
    save(proof.out/"pilot.json", data)
    print("Validated wet and dry preflight", flush=True)
    if not quick:
        data["optics"] = optics(proof)
        save(proof.out/"optics.json", data["optics"])
        data["edits"] = edits(proof)
        data["physics_parity"] = parity(proof, "physics", SCENE, EXAMPLE/"stills.json",
                                         ("--views", EXAMPLE/"views.json", *SUNK))
        data["feedback"] = feedback(proof)
        data["movie"] = clip(proof)
        data["glints"] = glints(proof)
        save(proof.out/"editor.json", data)
        data["gameplay"] = gameplay(proof)
        if comparisons:
            data["comparison"] = compare(proof)
    return dict(data, status="PASS", preflight_only=quick)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--preflight", action="store_true", help="only check shader, wet and dry controls")
    mode.add_argument("--compare", action="store_true", help="also rebuild the two historical editors")
    mode.add_argument("--all", action="store_true", help="build, run CPU and legacy gates, compare and benchmark")
    parser.add_argument("--reference", type=Path, help="reuse a local Cycles run for the full PBR gate")
    parser.add_argument("-j", "--jobs", type=int, default=8, help="build workers for --all")
    args = parser.parse_args()
    if args.out is None:
        args.out = Path("runs")/f"water-{time.time_ns()}"
        sys.argv.extend(("--out", str(args.out)))
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a new directory under runs/")
    if args.all:
        from water_checks import all_checks
        if args.bin != Path("build/release/bin") or args.jobs < 1:
            parser.error("--all builds the release preset and requires a positive job count")
        if args.reference and not args.reference.resolve().is_relative_to(Path("runs").resolve()):
            parser.error("Use a reference under runs/")
        reference = args.reference and args.reference.resolve().relative_to(Path.cwd())
        return all_checks(args.out.resolve().relative_to(Path.cwd()), reference, args.jobs)
    if args.reference:
        parser.error("--reference requires --all")
    audit_native_tests(args.out)
    proof = WaterProof(args.out, args.bin)
    try:
        data = verify(proof, args.preflight, args.compare)
    finally:
        proof.finish()
    save(proof.out/"water.json", data)
    print("PASS", proof.out/"water.json")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError, sp.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
