"""Combine the two synchronized Cycles cameras for an eight-second readback loop."""

import argparse
import json
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from sheets_unit07 import ASSET, PAPER, ROOT, RULE, check_captures, label, place, save

FRAMES = range(1, 97)
KEYS = {1: (0, 0), 20: (0, 0), 36: (52, 0), 56: (147, 0), 74: (147, 220), 96: (0, 0)}
HIGHLIGHT = "#d66610"


def readback(folder, asset):
    expected = [f"{view}-{i:02d}.png" for view in ("body", "hand") for i in FRAMES]
    check_captures(folder, "clip", [*expected, "measurements.json"], asset)
    samples = json.loads((folder / "measurements.json").read_text())
    if [v["frame"] for v in samples] != list(FRAMES):
        raise ValueError("Incomplete motion capture")
    for frame in FRAMES:
        with Image.open(folder / f"hand-{frame:02d}.png") as file:
            red, green, blue, alpha = np.asarray(file.convert("RGBA")).transpose(2, 0, 1)
        orange = (red > 175) & (green > 65) & (green < 196) & (blue < 100) & (alpha > 200)
        if orange.mean() < 0.006:
            raise ValueError(f"Cuff finish missing in hand frame {frame}")
        cyan = (red < 180) & (green > 210) & (blue > 212) & (alpha > 200)
        if (56 <= frame <= 74 and cyan.sum() < 100) or ((frame <= 44 or frame >= 84) and cyan.any()):
            raise ValueError(f"Incorrect nozzle emission in hand frame {frame}")
    for frame, (angle, lift) in KEYS.items():
        v = samples[frame - 1]
        if abs(v["jaw_deg"] - angle) > 0.01 or abs(v["lift_mm"] - lift) > 0.01:
            raise ValueError(f"Unexpected pose at frame {frame}")
    return samples


def compose(folder, sample):
    page = Image.new("RGB", (1280, 720), PAPER)
    draw = ImageDraw.Draw(page)
    frame, angle, lift = sample["frame"], sample["jaw_deg"], sample["lift_mm"]
    place(page, folder, f"body-{frame:02d}", 343, 0, 720)
    draw.line((681, 42, 681, 678), fill=RULE, width=2)
    label(page, f"unit-07   /   F {frame:03d}", 980, 70, 26, 0.20)
    place(page, folder, f"hand-{frame:02d}", 980, 89, 428)
    label(page, f"JAWS  ±{angle:.1f}°", 980, 537, 26, 0.19)
    label(page, f"LIFT  +{lift:.1f} mm", 980, 585, 19, 0.17)
    draw.line((753, 650, 1207, 650), fill=RULE, width=3)
    for mark in (*KEYS, frame):
        x = round(753 + (mark - 1) * 454 / 95)
        r = 9 if mark == frame else 5
        draw.ellipse((x - r, 650 - r, x + r, 650 + r), fill=HIGHLIGHT if mark == frame else RULE)
    return page


def video_encoder(path, *, repeat=False):
    """Stream 720p RGB frames to a software-only H.264 encoder."""
    args = [
        "ffmpeg",
        "-v",
        "error",
        "-y",
        "-hwaccel",
        "none",
        "-f",
        "rawvideo",
        "-pixel_format",
        "rgb24",
        "-video_size",
        "1280x720",
        "-framerate",
        "24",
        "-i",
        "-",
    ]
    if repeat:
        args.extend(["-vf", "loop=loop=1:size=96:start=0", "-frames:v", "192"])
    args.extend(
        [
            "-an",
            "-c:v",
            "libx264",
            "-threads",
            "4",
            "-pix_fmt",
            "yuv420p",
            "-crf",
            "16",
            "-movflags",
            "+faststart",
            str(path),
        ]
    )
    return subprocess.Popen(args, stdin=subprocess.PIPE)


def encode(folder, target, samples):
    strip = Image.new("RGB", (4 * 500, 3 * 456), PAPER)
    selected = (1, 22, 28, 36, 40, 44, 48, 52, 56, 74, 85, 96)
    with video_encoder(target / "unit-07.mp4", repeat=True) as encoder:
        for sample in samples:
            page = compose(folder, sample)
            encoder.stdin.write(page.tobytes())
            frame = sample["frame"]
            if frame in selected:
                row, col = divmod(selected.index(frame), 4)
                x, y = col * 500 + 250, row * 456
                place(strip, folder, f"hand-{frame:02d}", x, y, 400)
                label(strip, f"F {frame:02d}   /   ±{sample['jaw_deg']:.1f}°", x, y + 410, 22, 0.18)
    if encoder.returncode:
        raise RuntimeError(f"ffmpeg exited {encoder.returncode}")
    save(strip, target, "gripper-sweep")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "runs/unit-07")
    parser.add_argument("--asset", type=Path, default=ASSET / "unit-07.glb")
    args = parser.parse_args()
    folder = args.out / "motion"
    encode(folder, args.out, readback(folder, args.asset))
