"""Lay out the three CPU Cycles images and optional motion and angle studies."""

import argparse
from pathlib import Path

import numpy as np
from clip_unit07 import FRAMES, video_encoder
from PIL import Image, ImageDraw
from sheets_unit07 import ASSET, ROOT, RULE, check_captures, label, place, save
from unit07_shots import ANGLES, ASSEMBLY
from verify_unit07_modes import DIRECTORY, MODES

PAPER = "#dbd1ce"
TITLES = {"combat": "COMBAT", "flight": "FLIGHT", "terraforming": "TERRAFORMING"}


def check_image(path):
    with Image.open(path) as file:
        r, g, b, a = np.asarray(file.convert("RGBA")).transpose(2, 0, 1)
    solid = a > 215
    if solid[0].any() or solid[-1].any() or solid[:, 0].any() or solid[:, -1].any():
        raise ValueError(f"{path.name}: clipped subject")
    orange = (r > 174) & (g > 60) & (g < 196) & (b < 96) & solid
    cyan = (r < 185) & (g > 210) & (b > 212) & solid
    combat = path.stem.startswith("combat-")
    f = int(path.stem.removeprefix("combat-")) if combat else 0
    if not (31 <= f <= 42) and orange.mean() < 0.012:
        raise ValueError(f"{path.name}: missing orange finish")
    # Only the combat rig has no other cyan emitter during the first blink.
    # Require the blue assembly, and check its disappearance at full lock.
    if combat:
        blue = (r < 165) & (g > 78) & (g < 208) & (b > 238) & solid
        if 9 <= f <= 24 and blue.mean() < 0.004:
            raise ValueError(f"{path.name}: missing blue armor")
        if (f == 1 or f >= 51) and blue.mean() > 0.001:
            raise ValueError(f"{path.name}: blue armor outside deployment")
        if f in (9, 10):
            # Two narrow luminous center strips remain visible through the blink.
            eyes = np.array_split(cyan, 2, axis=1)
            if cyan.mean() >= 0.00055 or min(part.mean() for part in eyes) < 0.00005:
                raise ValueError(f"{path.name}: missing combat blink")
            return
        if f in (35, 36):
            # Both versions of the shell are submerged in blue. Check
            # the full height so a flash confined to the torso cannot pass.
            rows = np.flatnonzero(solid.any(axis=1))
            if not len(rows) or orange.mean() > 0.00005:
                raise ValueError(f"{path.name}: incomplete discharge")
            extent = slice(rows[0], rows[-1] + 1)
            energy = solid & (b.astype(int) > r + 32.0) & (b.astype(int) > g + 22.0)
            for region, body in zip(np.array_split(energy[extent], 4), np.array_split(solid[extent], 4)):
                if not body.any() or region.sum() < body.sum() * 0.94:
                    raise ValueError(f"{path.name}: missing full-body discharge")
        if 32 <= f <= 35:
            # All four LED banks shutter before the sloped eyes switch on.
            if blue.mean() < 0.003:
                raise ValueError(f"{path.name}: missing equipment glow")
            return
    if path.stem.startswith("flight"):
        # The eyes can shutter during flight. The two broad plumes are
        # translucent, so measure each alongside the two solid emitters.
        jets = (r < 185) & (g > 210) & (b > 212) & (a > 75) & ~solid
        for mask, threshold, feature in ((jets, 0.008, "jet"), (cyan, 0.00018, "solid emitter")):
            if min(half.mean() for half in np.array_split(mask, 2, axis=1)) < threshold:
                raise ValueError(f"{path.name}: missing flight {feature}")
        return
    if cyan.mean() < 0.0004:
        raise ValueError(f"{path.name}: missing emission")


def validate(args):
    folder = args.folder / args.view
    for mode in ["combat"] if args.view == "assembly" else MODES:
        if args.view == "hero":
            names = [mode + ".png"]
        else:
            frames = {"clip": FRAMES, "angles": ANGLES, "assembly": ASSEMBLY}[args.view]
            names = [f"{mode}-{f:02d}.png" for f in frames]
        check_captures(folder, mode, names, args.assets / f"unit-07-{mode}.glb")
        if args.view != "angles":
            for name in names:
                check_image(folder / name)
    return folder


def sheet(folder, target):
    # At equal display height, reserve more horizontal space for the projected soil.
    page = Image.new("RGB", (4370, 1172), PAPER)
    for mode, center in zip(MODES, (709, 2075, 3451)):
        place(page, folder, mode, center, 8, 1090)
        label(page, TITLES[mode], center, 1113, 36)
    save(page, target, "modes")


def angles(folder, target):
    page = Image.new("RGB", (3 * 964, 3 * 802), PAPER)
    for row, mode in enumerate(MODES):
        for i, frame in enumerate(ANGLES):
            x, y = i * 964 + 482, row * 802
            place(page, folder, f"{mode}-{frame:02d}", x, y, 756)
            label(page, f"{TITLES[mode]}   /   F {frame:02d}", x, y + 759, 22, 0.21)
    save(page, target, "mode-angles")


def assembly(folder, target):
    page = Image.new("RGB", (3 * 1036, 3 * 922), PAPER)
    for i, (frame, title) in enumerate(ASSEMBLY.items()):
        x, y = (i % 3) * 1036 + 518, (i // 3) * 922
        place(page, folder, f"combat-{frame:02d}", x, y, 842)
        label(page, f"{title}   /   F {frame:02d}", x, y + 861, 27, 0.18)
    save(page, target, "assembly")


def movie(folder, target):
    with video_encoder(target / "unit-07-modes.mp4") as encoder:
        for mode in MODES:
            for frame in FRAMES:
                page = Image.new("RGB", (1280, 720), PAPER)
                draw = ImageDraw.Draw(page)
                place(page, folder, f"{mode}-{frame:02d}", 640, 0, 646)
                label(page, TITLES[mode], 640, 664, 23)
                label(page, "unit-07", 115, 665, 18, 0.2)
                label(page, f"F {frame:02d}", 1165, 665, 18, 0.2)
                draw.line((58, 698, 1222, 698), fill=RULE, width=2)
                draw.line((58, 698, round(58 + 1164 * frame / 96), 698), fill="#ca5e14", width=3)
                encoder.stdin.write(page.tobytes())
    if encoder.returncode:
        raise RuntimeError(f"ffmpeg exited {encoder.returncode}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--in", dest="folder", type=Path, default=ROOT / "runs/unit-07/modes")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--assets", type=Path, default=DIRECTORY)
    parser.add_argument("--view", choices=["hero", "clip", "angles", "assembly"], default="hero")
    options = parser.parse_args()
    files = validate(options)
    destination = options.out or (
        ASSET / "previews" if options.view in ("hero", "assembly") else options.folder
    )
    destination.mkdir(parents=True, exist_ok=True)
    {"hero": sheet, "clip": movie, "angles": angles, "assembly": assembly}[options.view](files, destination)
