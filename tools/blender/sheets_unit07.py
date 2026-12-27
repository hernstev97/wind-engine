"""Lay out CPU Cycles captures and type on the original concept sheet scale."""

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
ASSET = ROOT / "assets/characters/default-robot"
PAPER, INK, RULE = "#f6f2f1", "#332f2e", "#c5bdba"


def check_captures(folder, key, expected, asset):
    info = json.loads((folder / f"{key}.json").read_text())
    digest = hashlib.sha256(asset.read_bytes()).hexdigest()
    if (info["asset"], info["engine"], info["device"]) != (digest, "CYCLES", "CPU"):
        raise ValueError(f"{key}: stale or non-CPU capture")
    if set(info["captures"]) != set(expected):
        raise ValueError(f"{key}: wrong set of captures")
    for name, saved in info["captures"].items():
        if hashlib.sha256((folder / name).read_bytes()).hexdigest() != saved:
            raise ValueError(f"{key}: {name} has changed since rendering")


def check_optics(folder):
    """Measure the image, so an occluded or unlit lens cannot pass on metadata."""

    def cyan(name):
        with Image.open(folder / f"{name}.png") as file:
            red, green, blue, alpha = np.asarray(file.convert("RGBA")).transpose(2, 0, 1)
        return (red < 180) & (green > 210) & (blue > 212) & (alpha > 200)

    face = cyan("front")
    height = face.shape[0]
    eyes = face[height // 5 : height * 2 // 5]
    for half in np.array_split(eyes, 2, axis=1):
        if half.sum() < 0.0005 * face.size:
            raise ValueError("Both eyes must be visible and luminous from the front")
    for name in ("grip", "open", "thrust"):
        lens = cyan(name)
        active = lens.mean()
        if (name == "thrust" and active < 0.001) or (name != "thrust" and active > 0.00005):
            raise ValueError(f"{name}: unexpected nozzle emission in the hand capture")


def label(page, text, x, y, size, spacing=0.28):
    draw = ImageDraw.Draw(page)
    font = ImageFont.truetype("DejaVuSans-Bold.ttf", size)
    gap = size * spacing
    spans = [font.getlength(c) + gap for c in text]
    left = x - (sum(spans) - gap) / 2
    for char, span in zip(text, spans):
        draw.text((round(left), y), char, font=font, fill=INK, anchor="lm")
        left += span


def place(page, folder, name, x, y, pixels):
    """Feather only the shadow catcher outside the subject at tile boundaries."""
    with Image.open(folder / f"{name}.png") as file:
        tile = file.convert("RGBA")
    w, h = tile.size
    alpha = np.asarray(tile.getchannel("A"))
    edge = np.minimum(np.arange(w), np.arange(w)[::-1]) / (w * 0.18)
    margin = np.minimum(edge, np.arange(h)[::-1, None] / (h * 0.05)).clip(0, 1)
    mask = np.where(alpha >= 240, 1, margin**2 * (3 - 2 * margin))
    tile.putalpha(Image.fromarray((alpha * mask).astype(np.uint8)))
    tile = tile.resize((round(pixels * w / h), pixels), Image.Resampling.LANCZOS)
    page.paste(tile, (round(x - tile.width / 2), y), tile)


def save(page, folder, name):
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / f"{name}.webp"
    page.save(target, quality=94, method=6, exact=True)
    print(target.name, page.size, target.stat().st_size)


def turnaround(folder, target):
    w, h = 840, 1254
    page = Image.new("RGB", (4 * w, h + 68), PAPER)
    draw = ImageDraw.Draw(page)
    for z in (0, 251, 423, 551, 639, 844, 957):
        y = round(h * (1.06 - z / 1000) / 1.12)
        draw.line((28, y, page.width - 28, y), fill=RULE, width=2 if z == 0 else 1)
    for i, (name, title) in enumerate(
        [("front", "FRONT"), ("side", "SIDE"), ("back", "BACK"), ("quarter", "3/4")]
    ):
        x = w * (i + 0.5)
        place(page, folder, name, x, 0, h)
        label(page, title, x, h + 14, 34, 0.42)
    save(page, target, "turnaround")


def comparison(folder):
    # Reference front, side and rear are 772 px high. The same scale applies below.
    ref = Image.open(ROOT / "assets/concepts/default-robot/neutral-turnaround.webp").convert("RGB")
    page = Image.new("RGB", (ref.width, ref.height * 2), PAPER)
    page.paste(ref)
    draw = ImageDraw.Draw(page)
    for y in (63, 151, 309, 376, 452, 517, 614, 802):
        draw.line((20, ref.height + y, ref.width - 20, ref.height + y), fill=RULE)
    for name, x in [("front", 356), ("side", 906), ("back", 1422)]:
        place(page, folder, name, x, ref.height - 16, 865)
        label(page, name.upper(), x, ref.height + 846, 24, 0.5)
    save(page, folder, "comparison")


def parts(folder, target):
    w, h = 800, 1710
    page = Image.new("RGB", (w * 3, h), PAPER)
    draw = ImageDraw.Draw(page)
    for i, (top, bottom) in enumerate([("core", "grip"), ("arm", "open"), ("leg", "thrust")]):
        x = w * (i + 0.5)
        place(page, folder, top, x, 66, 1040)
        place(page, folder, bottom, x, 1114, 516)
        label(page, top.upper(), x, 57, 48, 0.36)
        label(page, bottom.upper(), x, 1640, 36, 0.41)
        for side in (-1, 1):
            draw.line((x + side * 163, 57, x + side * 346, 57), fill=RULE, width=2)
    draw.line((42, 1108, page.width - 42, 1108), fill=RULE, width=2)
    for x in (w, 2 * w):
        draw.line((x, 30, x, 1082), fill=RULE, width=2)
        draw.line((x - 30, 1380, x + 30, 1380), fill="#837e7c", width=5)
        draw.line([(x + 12, 1363), (x + 30, 1380), (x + 12, 1397)], fill="#837e7c", width=5)
    save(page, target, "parts")


def poses(folder, target):
    w, h = 980, 1110
    page = Image.new("RGB", (3 * w, 2 * h), PAPER)
    for i, (frame, title) in enumerate(
        [
            (1, "NEUTRAL"),
            (20, "REACH"),
            (36, "OPEN 52°"),
            (56, "THRUST ±147°"),
            (74, "HOVER +220 mm"),
            (96, "RESET"),
        ]
    ):
        x = w * (i % 3 + 0.5)
        y = i // 3 * h
        place(page, folder, f"pose-{frame:02d}", x, y, 1044)
        label(page, title, x, y + 1049, 33, 0.22)
    save(page, target, "poses")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--in", dest="folder", type=Path, default=ROOT / "runs/unit-07")
    parser.add_argument("--out", type=Path, default=ASSET / "previews")
    parser.add_argument("--asset", type=Path, default=ASSET / "unit-07.glb")
    args = parser.parse_args()
    for key, names in {
        "turnaround": ("front", "side", "back", "quarter"),
        "parts": ("core", "arm", "leg"),
        "hands": ("grip", "open", "thrust"),
        "poses": [f"pose-{i:02d}" for i in (1, 20, 36, 56, 74, 96)],
    }.items():
        check_captures(args.folder, key, (f"{name}.png" for name in names), args.asset)
    check_optics(args.folder)
    turnaround(args.folder, args.out)
    comparison(args.folder)
    parts(args.folder, args.out)
    poses(args.folder, args.out)
