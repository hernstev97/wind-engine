#!/usr/bin/env python3
"""Compare two saved RGB or scene-linear images, or inspect a timing report. CPU only."""

import argparse
import json
import math
from pathlib import Path
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from capture_timings import summarize
from setup_deps import require, sha256

# Fixed scales across runs. Stops are maximum absolute channel error in RGB8 units.
RGB_RAMP = [(0, "#0b1020"), (4, "#263e92"), (16, "#008db7"), (32, "#22c8a9"),
            (64, "#ffe15c"), (128, "#ff673e"), (192, "#d52051"), (255, "#fff5ed")]
EV_RAMP = [(-3, "#e1fbff"), (-1, "#27b4f0"), (0, "#0b1020"), (1, "#fa8b38"), (3, "#fff6cb")]


def colorize(values, ramp):
    stops, colors = zip(*ramp)
    rgb = np.array([list(bytes.fromhex(c[1:])) for c in colors])
    return Image.fromarray(np.stack([np.interp(values, stops, c) for c in rgb.T], -1).astype("u1"))


def load(path, size):
    if path.name.lower().endswith(".rgba16f.bin"):
        width, height = size
        require(path.stat().st_size == width * height * 8, "wrong buffer length, check --size")
        pixels = np.fromfile(path, "<f2").reshape(height, width, 4)
    elif path.suffix.lower() == ".exr":
        import OpenEXR
        with OpenEXR.File(str(path), separate_channels=True) as image:
            require(len(image.parts) == 1, "expected one EXR part")
            pixels = np.stack([image.channels()[c].pixels for c in "RGB"], -1)
            require(pixels.dtype.kind == "f", "expected floating point EXR channels")
    else:
        with Image.open(path, formats=("PNG", "WEBP")) as image:
            require(image.n_frames == 1, "expected one frame")
            return np.asarray(image.convert("RGB")), None
    require(np.isfinite(pixels).all(), "non-finite HDR sample")
    linear = pixels[:, :, :3].astype(np.float64)
    # One shared preview transform, never normalize each side independently.
    positive = np.maximum(0, linear)
    preview = np.rint(255 * (positive / (1 + positive)) ** (1 / 2.2)).astype("u1")
    return preview, linear


def largest(mask):
    """Union overlapping runs on successive scanlines, including diagonal contacts."""
    parents, boxes, prior = [], [], []

    def root(i):
        while parents[i] != i:
            parents[i] = parents[parents[i]]
            i = parents[i]
        return i

    for y, row in enumerate(mask):
        edges = np.flatnonzero(np.diff(np.r_[False, row, False])).tolist()
        current, start = [], 0
        for left, right in zip(edges[::2], edges[1::2]):
            i = len(parents)
            parents.append(i)
            boxes.append([right - left, left, y, right, y + 1])
            current.append((left, right, i))
            while start < len(prior) and prior[start][1] < left:
                start += 1
            j = start
            while j < len(prior) and prior[j][0] <= right:
                other = root(prior[j][2])
                if other != i:
                    parents[other] = i
                    a, b = boxes[i], boxes[other]
                    a[0] += b[0]
                    a[1] = min(a[1], b[1])
                    a[2] = min(a[2], b[2])
                    a[3] = max(a[3], b[3])
                j += 1
        prior = current
    best = max((box for i, box in enumerate(boxes) if i == parents[i]),
               key=lambda b: b[0], default=None)
    return (best[0], best[1:]) if best else (0, None)


def montage(a, b, heat, report):
    width, height = heat.size
    scale = max(1, min(math.ceil(320 / width), 640 // height))
    w, h = max(320, width * scale), height * scale
    sheet = Image.new("RGB", (3 * w + 16, h + 92), "#101827")
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.load_default(size=min(22, max(14, w // 36)))
    for i, (label, image) in enumerate([("A   /   Reference", Image.fromarray(a)),
                                        ("B   /   Candidate", Image.fromarray(b)),
                                        ("Absolute RGB error", heat)]):
        x = i * (w + 8)
        draw.text((x + 10, 11), label, font=font)
        sheet.paste(image.resize((width * scale, h), Image.Resampling.NEAREST), (x, 43))
    bbox = report["top_error_bbox"]
    if bbox:
        x0, y0, x1, y1 = [v * scale for v in bbox]
        draw.rectangle((x + max(0, x0 - 4), 43 + max(0, y0 - 4), x + min(w - 1, x1 + 3),
                        43 + min(h - 1, y1 + 3)), outline="#f2f7ff", width=2)
    draw.text((10, h + 55), f"MAE   {report['mae_rgb8']:.3f}     /     Peak   {report['max_rgb8']}",
              font=font)
    draw.text((w + 18, h + 55), f"Largest   {report['top_error_pixels']} px   {bbox or ''}", font=font)
    draw.text((x + 8, h + 55), "0", font=font)
    sheet.paste(colorize(np.linspace(0, 255, w - 85)[None, :], RGB_RAMP).resize((w - 85, 15)),
                (x + 30, h + 59))
    draw.text((x + w - 48, h + 55), "255", font=font)
    return sheet


def maximum_xy(values):
    y, x = np.unravel_index(values.argmax(), values.shape)
    return [int(x), int(y)] if values[y, x] else None


def compare(args):
    a, left = load(args.images[0], args.size)
    b, right = load(args.images[1], args.size)
    require(a.shape == b.shape, "image dimensions differ")
    require((left is None) == (right is None), "cannot compare display and linear inputs")
    delta = np.abs(a.astype(np.int16) - b)
    peak = delta.max(axis=2)
    p95, p99 = np.quantile(delta, [.95, .99], method="inverted_cdf")
    report = {"size": list(a.shape[1::-1]), "mae_rgb8": float(delta.mean()), "p95_rgb8": int(p95),
              "p99_rgb8": int(p99), "max_rgb8": int(peak.max()), "peak_xy": maximum_xy(peak),
              "changed_pixels": int(np.count_nonzero(peak)), "bbox_format": "xyxy-exclusive",
              "limits": {"mae_rgb8": args.max_mae, "peak_rgb8": args.max_peak,
                         "cluster_threshold": args.cluster_threshold, "cluster_pixels": args.max_cluster}}
    mask = peak >= args.cluster_threshold
    failed = []
    images = {"heatmap.png": colorize(peak, RGB_RAMP)}
    if left is not None:
        def luminance(rgb):
            return np.maximum(1e-6, rgb @ [0.2126, 0.7152, 0.0722])

        # A power-of-two ratio should land exactly on an integer stop at the gate.
        ev = np.log2(luminance(right) / luminance(left))
        linear = np.abs(left - right).max(axis=2)
        report.update(max_abs_linear=float(linear.max()), max_abs_linear_xy=maximum_xy(linear),
                      max_abs_ev_xy=maximum_xy(np.abs(ev)), mae_abs_ev=float(np.abs(ev).mean()),
                      max_abs_ev=float(np.abs(ev).max()), min_ev=float(ev.min()), max_ev=float(ev.max()),
                      changed_pixels=int(np.count_nonzero(linear)))
        report["limits"].update(abs_ev=args.max_ev, abs_linear=args.max_linear)
        mask |= (np.abs(ev) > args.max_ev) | (linear > args.max_linear)
        images["ev.png"] = colorize(ev, EV_RAMP)
        images["linear.png"] = colorize(linear * 255, RGB_RAMP)
        if report["max_abs_ev"] > args.max_ev:
            failed.append("EV")
        if report["max_abs_linear"] > args.max_linear:
            failed.append("LINEAR")
    count, bbox = largest(mask)
    report.update(top_error_pixels=count, top_error_bbox=bbox)
    if report["mae_rgb8"] > args.max_mae:
        failed.append("MAE")
    if report["max_rgb8"] > args.max_peak:
        failed.append("PEAK")
    if count > args.max_cluster:
        failed.append("CLUSTER")
    if args.montage:
        images["montage.png"] = montage(a, b, images["heatmap.png"], report)
    for name, image in images.items():
        image.save(args.out / name)
    return {**report, "failed": failed, "input_sha256": [sha256(p) for p in args.images],
            "files_sha256": {name: sha256(args.out / name) for name in images}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path, nargs="*", metavar="IMAGE")
    parser.add_argument("--out", type=Path, default=Path("runs/inspect-diff"))
    parser.add_argument("--timings", type=Path, help="report.json, capture.json, build.json or rebuild.json")
    parser.add_argument("--size", default="960x540", help="WIDTHxHEIGHT for little-endian RGBA16F")
    parser.add_argument("--montage", action="store_true")
    parser.add_argument("--max-mae", type=float, default=2)
    parser.add_argument("--max-peak", type=int, default=64)
    parser.add_argument("--cluster-threshold", type=int, default=16, help="inclusive pixel peak in RGB8")
    parser.add_argument("--max-cluster", type=int, default=3, help="allowed 8-connected pixels")
    parser.add_argument("--max-ev", type=float, default=1)
    parser.add_argument("--max-linear", type=float, default=.25)
    args = parser.parse_args()
    report = {"schema": 1, "tool": "inspect_diff", "status": "FAIL", "code": "INVALID_INPUT", "exit_code": 2}
    destination = args.out / "report.json"
    writable = False
    try:
        for name in ("heatmap.png", "ev.png", "linear.png", "montage.png", "report.json"):
            target = args.out / name
            require(not target.is_symlink() and (not target.exists() or target.stat().st_nlink == 1),
                    f"unsafe output link: {name}")
            require(all(p.resolve() != target.resolve() for p in [*args.images, args.timings] if p),
                    "output would overwrite an input")
        if destination.exists():
            require(json.loads(destination.read_text()).get("tool") == "inspect_diff",
                    "choose another --out to preserve the existing report")
        args.out.mkdir(parents=True, exist_ok=True)
        writable = True
        require(len(args.images) == 2 or (not args.images and args.timings and not args.montage),
                "provide two images or --timings")
        require(all(math.isfinite(v) and v >= 0 for v in (args.max_mae, args.max_peak, args.max_cluster,
                                                          args.max_ev, args.max_linear))
                and 1 <= args.cluster_threshold <= 255, "invalid thresholds")
        args.size = tuple(map(int, args.size.lower().split("x")))
        require(len(args.size) == 2 and min(args.size) > 0, "expected WIDTHxHEIGHT")
        if args.timings:
            report["timings"] = summarize(json.loads(args.timings.read_text()))
        if args.images:
            report.update(compare(args))
        if report.get("failed"):
            report.update(code="DIFFERENCE", exit_code=3)
        else:
            report.update(status="PASS", code="OK", exit_code=0)
    except (OSError, ValueError, TypeError, RuntimeError, ImportError, KeyError, AttributeError,
            OverflowError, Image.DecompressionBombError) as error:
        report.update(status="FAIL", code="INVALID_INPUT", exit_code=2, error=str(error))
    if writable:
        try:
            destination.write_text(json.dumps(report, allow_nan=False, indent=2) + "\n")
        except OSError as error:
            report.update(status="FAIL", code="OUTPUT", exit_code=2, error=str(error))
    print(json.dumps(report, allow_nan=False))
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
