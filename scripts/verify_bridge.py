#!/usr/bin/env python3
"""Verify the six-plank editor scene on an exclusively locked Vulkan device."""
import argparse
from pathlib import Path
import sys

from bridge_bench import edit_rounds, gameplay, latency, launches
from bridge_pixels import controls, native_quality, preflight
from bridge_window import clip, first_ball, gestures, transport
from editor_window import Proof, save


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new directory under runs/")
    parser.add_argument("--bin", type=Path, default=Path("build/release/bin"))
    parser.add_argument("--preflight", action="store_true", help="only verify visibility and warnings")
    parser.add_argument("--clip", action="store_true", help="record a real-time 720p MP4")
    parser.add_argument("--bench", action="store_true", help="30 edits, 30 starts, 3 native A/B pairs")
    args = parser.parse_args()
    root = args.out.resolve()
    if not root.is_relative_to(Path("runs").resolve()) or root.exists():
        parser.error("Choose a new directory under runs/")
    if args.preflight and (args.clip or args.bench):
        parser.error("Preflight alone cannot include the long runs")
    proof = Proof(root.relative_to(Path.cwd()), args.bin)
    info = {}
    try:
        info["preflight_ms"] = preflight(proof)["elapsed_ms"]
        if args.preflight:
            return
        info["contributions"] = controls(proof)
        info["authoring"] = gestures(proof)
        info["first_ball"] = first_ball(proof)
        if args.clip:
            info["clip"] = clip(proof)
        info["latency"] = latency(proof)
        info["transport"] = transport(proof)
        if args.bench:
            info["gtao_mae_rgb8"] = native_quality(proof)
            info["edit_p95_ms"] = edit_rounds(proof)
            info["rendercheck_p95_ms"] = launches(proof)
            info["gameplay"] = gameplay(proof)
    finally:
        proof.finish()
    save(root/"bridge.json", info)
    print("PASS", proof.out/"bridge.json")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError) as error:
        print(error, file=sys.stderr)
        sys.exit(3)
