#!/usr/bin/env python3
"""Exercise the actual SDL swapchain, never the host display."""
import argparse
import json
import os
from pathlib import Path
import statistics

from editor_window import CLOCK, Editor, Proof, check, ms, safe_gpu, save
from headless_window import isolate_window_tests, require_nested


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.out.exists() or not args.out.resolve().is_relative_to(Path("runs").resolve()):
        parser.error("Choose a fresh directory under runs/")
    isolate_window_tests(args.out)
    require_nested(os.environ)
    proof = Proof(args.out, Path("build/release/bin"), swapchain=True)
    samples = []
    try:
        with Editor(proof, proof.out, "examples/robot/scene.json", "--character", "robot",
                    "--grass", "--tick", 0) as app:
            client = app.window
            for cycle in range(6):
                for w, h in [(960, 540), (1920, 1080), (2560, 1440), (3840, 2160),
                             (1280, 720), (1111, 777)]:
                    start = CLOCK()
                    client.window.configure(width=w, height=h)
                    client.display.sync()
                    state = app.wait(lambda d: (d["render_width"], d["render_height"]) == (w, h))
                    latency = ms(start)
                    state = app.wait(lambda d: d["presented_frames"] >= state["presented_frames"] + 3)
                    safe_gpu(state)
                    samples.append(dict(cycle=cycle, width=w, height=h, observed_ms=latency,
                                        tracked=state["allocation_bytes"], heap=state["vram_used_bytes"],
                                        presents=state["presented_frames"]))
                    print(samples[-1], flush=True)
    finally:
        proof.finish()
    report = json.loads((proof.out/"editor.json").read_text())
    check(report["peak_in_flight"] == 2 and report["validate_sync"], "No pipelined presentation")
    usage = [s["heap"] for s in samples if s["width"] == 1280]
    tracked = [s["tracked"] for s in samples if s["width"] == 1280]
    check(len(set(tracked)) == 1 and max(usage)-min(usage) <= 64*1024**2, "Resize drift")
    save(proof.out/"resize.json", dict(samples=samples, peak=report["vram_peak_bytes"],
         drift=max(usage)-min(usage), tracked_drift=max(tracked)-min(tracked),
         median_observed_ms=statistics.median(s["observed_ms"] for s in samples),
         **{k: report[k] for k in ("peak_in_flight", "validate_sync", "validation_errors",
                                   "validation_warnings", "sync_errors")}))


if __name__ == "__main__":
    main()
